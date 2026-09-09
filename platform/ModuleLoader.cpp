#include "ModuleLoader.h"

#include <react-native-webos/ModuleAbi.h>

#include "PmLog.h"

#include <ReactCommon/CallInvoker.h>
#include <ReactCommon/TurboModule.h>

#include <folly/dynamic.h>
#include <folly/json.h>

#include <glog/logging.h>

#include <dirent.h>
#include <dlfcn.h>
#include <gnu/libc-version.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <type_traits>

// THE TAG MUST STAY A PLAIN OLD STRUCT, and these are what say so out loud.
//
// It is read out of another library's memory by a memcpy, written into a sidecar as JSON by
// a build script, and parsed back by whoever writes the next tool - so it has to mean the
// same thing to three readers with three toolchains. Standard layout is what makes the
// offsets agreed rather than implementation-defined; trivially copyable is what makes the
// memcpy in loadFrom legal rather than merely working today. Adding a member function with
// a virtual, a private field, or a base class would silently break either, and the failure
// would be a struct read at the wrong offsets rather than a compile error - which is
// exactly why the compile error is put here instead.
static_assert(std::is_standard_layout<RNModuleAbi>::value,
              "RNModuleAbi is read across a .so boundary by offset");
static_assert(std::is_trivially_copyable<RNModuleAbi>::value,
              "RNModuleAbi is copied out of a module's memory with memcpy");

namespace facebook::react::webos {
namespace {

// What this process can offer a module, as against what a module claims to need.
//
// GLIBCXX and CXXABI come from cmake/platform.cmake, which reads them off the very
// libstdc++.so.6 this build ships beside rn-app - `readelf -V` on the file app/CMakeLists.txt
// copies into lib/. Not a literal here, because the literal would be a second place to
// remember to bump on the day the NDK moves and the one that nobody would.
#ifndef RN_WEBOS_HAVE_GLIBCXX
#error "RN_WEBOS_HAVE_GLIBCXX must name the newest GLIBCXX_ this build ships"
#endif
#ifndef RN_WEBOS_HAVE_CXXABI
#error "RN_WEBOS_HAVE_CXXABI must name the newest CXXABI_ this build ships"
#endif

// A message the runtime refuses on. Error level, both to stderr and to PmLog, for the
// reason app/abiguard.cpp gives at length: SAM sends a native app's stderr to /dev/null, so
// a refusal that only prints is a feature that silently does not work.
void refuse(const char *what, const std::string &detail) {
    rn_webos_report("RNMODULEREFUSED", "[modules] refusing %s: %s", what, detail.c_str());
}

// A fixed char array out of a struct somebody else wrote, as a std::string. strnlen rather
// than strlen: the array may have arrived unterminated from a module that filled it by
// hand, and this is the first thing that touches it.
template <size_t N>
std::string field(const char (&value)[N]) {
    return std::string(value, strnlen(value, N));
}

// "3.4.31" as something orderable. Dotted decimal, any number of components, missing
// components read as zero - so "3.4" < "3.4.1" and "1.3" == "1.3.0", which is what the
// GLIBCXX_ and CXXABI_ tags mean.
std::vector<long> versionParts(const std::string &text) {
    std::vector<long> parts;
    size_t at = 0;
    while (at <= text.size()) {
        const size_t dot = text.find('.', at);
        const std::string piece = text.substr(at, dot == std::string::npos ? std::string::npos
                                                                           : dot - at);
        parts.push_back(piece.empty() ? 0 : strtol(piece.c_str(), nullptr, 10));
        if (dot == std::string::npos) {
            break;
        }
        at = dot + 1;
    }
    return parts;
}

// Whether `needed` is at most `have`. Both dotted decimal.
bool versionSatisfied(const std::string &needed, const std::string &have) {
    const std::vector<long> a = versionParts(needed);
    const std::vector<long> b = versionParts(have);
    for (size_t i = 0; i < std::max(a.size(), b.size()); ++i) {
        const long left = i < a.size() ? a[i] : 0;
        const long right = i < b.size() ? b[i] : 0;
        if (left != right) {
            return left < right;
        }
    }
    return true;
}

// The abiFlags bitfield in words, so a refusal says which switch differs rather than
// printing two hexadecimal numbers and leaving the reader to subtract them.
std::string flagWords(uint32_t flags) {
    std::string out;
    const struct {
        uint32_t bit;
        const char *name;
    } known[] = {
            {RN_ABI_RTTI, "rtti"},
            {RN_ABI_EXCEPTIONS, "exceptions"},
            {RN_ABI_CXX11_STRING, "cxx11-string"},
            {RN_ABI_DEBUG_CONTAINERS, "debug-containers"},
    };
    for (const auto &entry : known) {
        if ((flags & entry.bit) != 0) {
            out += out.empty() ? "" : "+";
            out += entry.name;
        }
    }
    uint32_t rest = flags;
    for (const auto &entry : known) {
        rest &= ~entry.bit;
    }
    if (rest != 0) {
        char extra[24];
        snprintf(extra, sizeof(extra), "%s0x%x", out.empty() ? "" : "+", rest);
        out += extra;
    }
    return out.empty() ? "none" : out;
}

std::string qrealWords(uint32_t width) {
    switch (width) {
        case RN_QREAL_ANY:
            return "any";
        case RN_QREAL_FLOAT:
            return "float";
        case RN_QREAL_DOUBLE:
            return "double";
        default:
            return std::to_string(width);
    }
}

// What this runtime is. RN_MODULE_ABI_INIT reads it out of the macros the compiler defines
// for the translation unit being compiled - which is the point: these are facts about how
// this file was built, and this file is built exactly as the rest of the runtime is.
RNModuleAbi runtimeAbi(uint32_t qrealWidth) {
    RNModuleAbi abi = RN_MODULE_ABI_INIT;
    // The one thing the compiler cannot say, because in a compat build it is not decided
    // until app/compat.cpp has asked the television which Qt it has.
    abi.qrealWidth = qrealWidth;
    return abi;
}

// The comparison, in one place, so that the sidecar and the exported struct are held to the
// same standard and a refusal reads the same whichever produced it. Empty return means
// compatible; anything else is the reason, naming both sides.
//
// The two names are what to call each side in the message - "runtime", "sidecar",
// "module" - because the whole value of this being one function is that the caller says
// which of the three comparisons failed. Three, not two: the sidecar is checked against the
// runtime, the module against the runtime, and then the sidecar against the module.
std::string incompatibility(const RNModuleAbi &ours, const RNModuleAbi &theirs,
                            const char *oursName, const char *theirsName) {
    std::ostringstream why;
    const auto disagree = [&](const char *what, const std::string &mine,
                              const std::string &yours) {
        why << what << " " << yours << " (" << theirsName << ") != " << mine << " ("
            << oursName << ")";
        return why.str();
    };

    // Exact, and each of these changes layout or type identity outright.
    if (theirs.abiFlags != ours.abiFlags) {
        return disagree("build switches", flagWords(ours.abiFlags), flagWords(theirs.abiFlags));
    }
    if (theirs.qrealWidth != RN_QREAL_ANY && theirs.qrealWidth != ours.qrealWidth) {
        return disagree("qreal", qrealWords(ours.qrealWidth), qrealWords(theirs.qrealWidth));
    }
    if (field(theirs.reactNative) != field(ours.reactNative)) {
        // "package", not "react-native": the value already starts with the words
        // react-native, and a label that repeats them reads as a stutter in the log.
        return disagree("package", field(ours.reactNative), field(theirs.reactNative));
    }
    if (field(theirs.target) != field(ours.target)) {
        return disagree("target", field(ours.target), field(theirs.target));
    }

    // Floors, compared with >=, because the things they name promise backward
    // compatibility. An unstated floor is not compared: see ModuleAbi.h for why a module
    // that has not measured its own symbol versions says nothing rather than guessing.
    if (theirs.cxxStd < ours.cxxStd) {
        return disagree("C++ standard", std::to_string(ours.cxxStd),
                        std::to_string(theirs.cxxStd));
    }
    const std::string glibcxx = field(theirs.minGlibcxx);
    if (!glibcxx.empty() && !versionSatisfied(glibcxx, RN_WEBOS_HAVE_GLIBCXX)) {
        return disagree("needs GLIBCXX_", RN_WEBOS_HAVE_GLIBCXX, glibcxx);
    }
    const std::string cxxabi = field(theirs.minCxxabi);
    if (!cxxabi.empty() && !versionSatisfied(cxxabi, RN_WEBOS_HAVE_CXXABI)) {
        return disagree("needs CXXABI_", RN_WEBOS_HAVE_CXXABI, cxxabi);
    }
    // Asked of the glibc actually under this process rather than of a constant naming the
    // oldest television: the same runtime binary runs on fourteen firmwares and on a
    // developer's desktop, and only one of those answers is right at a time.
    const std::string glibc = field(theirs.minGlibc);
    if (!glibc.empty() && !versionSatisfied(glibc, gnu_get_libc_version())) {
        return disagree("needs glibc", gnu_get_libc_version(), glibc);
    }
    return {};
}

// A string out of a JSON object into a fixed array, truncating. The sidecar is written by
// whoever built the module, so nothing about its shape may be assumed.
template <size_t N>
void readString(const folly::dynamic &object, const char *key, char (&out)[N]) {
    memset(out, 0, N);
    const folly::dynamic *value = object.get_ptr(key);
    if (value == nullptr || !value->isString()) {
        return;
    }
    const std::string text = value->asString();
    memcpy(out, text.data(), std::min(text.size(), N - 1));
}

uint32_t readNumber(const folly::dynamic &object, const char *key, uint32_t fallback) {
    const folly::dynamic *value = object.get_ptr(key);
    if (value == nullptr || !value->isInt()) {
        return fallback;
    }
    return static_cast<uint32_t>(value->asInt());
}

std::string readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    std::ostringstream all;
    all << in.rdbuf();
    return all.str();
}

}  // namespace

// The C entry points a module calls back through. Free functions rather than lambdas
// because RNRegistrar's members are plain function pointers - see the contract header for
// why a vtable is the one thing this boundary deliberately does not use.
struct ModuleLoaderBridge {
    static bool addModule(void *context, const char *name,
                          std::shared_ptr<TurboModule> module) {
        auto *self = static_cast<ModuleLoader *>(context);
        return self->addModule(name == nullptr ? std::string() : std::string(name),
                               std::move(module));
    }
    static std::shared_ptr<CallInvoker> callInvoker(void *context) {
        return static_cast<ModuleLoader *>(context)->callInvoker_;
    }
    static const char *appDir(void *context) {
        return static_cast<ModuleLoader *>(context)->appDir_.c_str();
    }
    static void onRuntimeTeardown(void *context, void (*fn)(void *user), void *user) {
        static_cast<ModuleLoader *>(context)->addTeardown(fn, user);
    }
};

ModuleLoader::ModuleLoader(std::shared_ptr<CallInvoker> callInvoker, std::string appDir,
                           uint32_t qrealWidth, Reserved reserved)
    : callInvoker_(std::move(callInvoker)),
      appDir_(std::move(appDir)),
      qrealWidth_(qrealWidth),
      reserved_(std::move(reserved)),
      registrar_(std::make_unique<RNRegistrar>()) {
    registrar_->context = this;
    registrar_->addModule = &ModuleLoaderBridge::addModule;
    registrar_->callInvoker = &ModuleLoaderBridge::callInvoker;
    registrar_->appDir = &ModuleLoaderBridge::appDir;
    registrar_->onRuntimeTeardown = &ModuleLoaderBridge::onRuntimeTeardown;
}

ModuleLoader::~ModuleLoader() {
    // The teardown callbacks should already have run from ~ReactHost, where the runtime is
    // still valid. This is the belt to that pair of braces: a host destroyed without going
    // through beginShutdown - the desktop host, a test - would otherwise free a module that
    // was never told to stop its thread.
    runTeardown();
    // NOTHING IS dlclose'd. See the header: unloading unmaps vtables and HostFunction
    // bodies that JSI may still call while it collects, and the modules being released on
    // the line above does not mean JavaScript has finished with them.
}

bool ModuleLoader::addModule(const std::string &name, std::shared_ptr<TurboModule> module) {
    if (name.empty() || module == nullptr) {
        refuse("a module", "rn_module_register passed an empty name or a null module");
        return false;
    }
    // A plugin may not answer to a name the runtime answers to. The provider in ReactHost
    // consults plugins last, so such a module could never be reached anyway - this is what
    // turns "quietly does nothing" into a line that says why.
    if (reserved_ && reserved_(name)) {
        refuse(name.c_str(),
               "the runtime serves this module itself; a plugin may not replace it");
        return false;
    }
    if (modules_.find(name) != modules_.end()) {
        refuse(name.c_str(), "another module in lib/modules/ already registered this name");
        return false;
    }
    modules_.emplace(name, std::move(module));
    names_.push_back(name);
    return true;
}

void ModuleLoader::addTeardown(void (*fn)(void *user), void *user) {
    if (fn != nullptr) {
        teardown_.push_back({fn, user});
    }
}

void ModuleLoader::runTeardown() {
    if (tornDown_) {
        return;
    }
    tornDown_ = true;
    // Reverse registration order, the way destructors run: a module registered later may
    // have subscribed to something an earlier one owns.
    for (auto it = teardown_.rbegin(); it != teardown_.rend(); ++it) {
        it->fn(it->user);
    }
    teardown_.clear();
}

std::shared_ptr<TurboModule> ModuleLoader::find(const std::string &name) const {
    const auto found = modules_.find(name);
    return found == modules_.end() ? nullptr : found->second;
}

void ModuleLoader::loadFrom(const std::string &directory) {
    DIR *dir = opendir(directory.c_str());
    if (dir == nullptr) {
        // Not a diagnostic. Most apps ship no native modules, so the directory not being
        // there is the ordinary case and saying so on every launch would be noise in the
        // one log a television gives us.
        return;
    }

    // Collected and sorted rather than registered as readdir hands them over: readdir's
    // order is the filesystem's, so two runs of the same app could otherwise load two
    // modules in two different orders, and the FIRST claimant of a name is the one that
    // keeps it.
    std::vector<std::string> objects;
    while (const dirent *entry = readdir(dir)) {
        const std::string name = entry->d_name;
        if (name.size() > 3 && name.compare(name.size() - 3, 3, ".so") == 0) {
            objects.push_back(name);
        }
    }
    closedir(dir);
    std::sort(objects.begin(), objects.end());

    const RNModuleAbi ours = runtimeAbi(qrealWidth_);
    for (const std::string &object : objects) {
        const std::string path = directory + "/" + object;
        const std::string sidecarPath = path.substr(0, path.size() - 3) + ".json";

        // FIRST, AND BEFORE dlopen. dlopen runs the module's static constructors before it
        // returns, so this is the only check that can still refuse without having executed
        // any of the module's code. See the header.
        const std::string sidecarText = readFile(sidecarPath);
        if (sidecarText.empty()) {
            refuse(object.c_str(),
                   "no readable " + object.substr(0, object.size() - 3) +
                           ".json beside it; the sidecar is what is checked before the "
                           "library is opened, so a module without one is not loaded");
            continue;
        }
        folly::dynamic sidecar;
        try {
            sidecar = folly::parseJson(sidecarText);
        } catch (const std::exception &error) {
            refuse(object.c_str(), std::string("its sidecar is not JSON: ") + error.what());
            continue;
        }
        if (!sidecar.isObject()) {
            refuse(object.c_str(), "its sidecar is not a JSON object");
            continue;
        }

        RNModuleAbi claimed{};
        claimed.magic = RN_MODULE_ABI_MAGIC;  // not in the sidecar; see ModuleAbi.h
        claimed.revision = readNumber(sidecar, "revision", 0);
        claimed.abiFlags = readNumber(sidecar, "abiFlags", 0);
        claimed.qrealWidth = readNumber(sidecar, "qrealWidth", RN_QREAL_ANY);
        claimed.cxxStd = readNumber(sidecar, "cxxStd", 0);
        readString(sidecar, "reactNative", claimed.reactNative);
        readString(sidecar, "target", claimed.target);
        readString(sidecar, "minGlibcxx", claimed.minGlibcxx);
        readString(sidecar, "minCxxabi", claimed.minCxxabi);
        readString(sidecar, "minGlibc", claimed.minGlibc);
        readString(sidecar, "compiler", claimed.compiler);
        readString(sidecar, "stdlib", claimed.stdlib);
        claimed.structSize = sizeof(RNModuleAbi);

        // On its own and before anything else is interpreted: the rest of the struct only
        // means what this file thinks it means once both sides agree which revision of the
        // contract they are speaking.
        if (claimed.revision != ours.revision) {
            refuse(object.c_str(),
                   "contract revision " + std::to_string(claimed.revision) +
                           " (sidecar) != " + std::to_string(ours.revision) + " (runtime)");
            continue;
        }
        if (const std::string why = incompatibility(ours, claimed, "runtime", "sidecar"); !why.empty()) {
            refuse(object.c_str(), why + " [" + field(claimed.compiler) + ", " +
                                           field(claimed.stdlib) + "]");
            continue;
        }

        // RTLD_NOW, not LAZY, and this is the same lesson app/abiguard.cpp is about: lazy
        // binding lets a library with an unresolvable symbol load happily and die at the
        // first call, hundreds of milliseconds later, somewhere that says nothing about
        // what is wrong. Resolving here turns that into a dlerror naming the symbol, at the
        // one moment there is somewhere to print it.
        //
        // RTLD_LOCAL so a module's own symbols are not added to the global lookup scope,
        // where a second module could bind to them by accident and two modules would share
        // one copy of whatever they happen to have named the same.
        void *handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (handle == nullptr) {
            refuse(object.c_str(), std::string("dlopen: ") + dlerror());
            continue;
        }
        // Deliberately never released - not even here, where the module is about to be
        // rejected. See the header: a rejected module's static constructors have already
        // run, and unmapping code that may have registered itself with something is worse
        // than leaving 30 kB mapped for the life of the process.

        auto abiOf = reinterpret_cast<const RNModuleAbi *(*)()>(dlsym(handle, "rn_module_abi"));
        auto registerWith =
                reinterpret_cast<void (*)(RNRegistrar *)>(dlsym(handle, "rn_module_register"));
        if (abiOf == nullptr || registerWith == nullptr) {
            refuse(object.c_str(),
                   "it exports no rn_module_abi/rn_module_register; see "
                   "include/react-native-webos/ModuleAbi.h");
            continue;
        }
        const RNModuleAbi *exported = abiOf();
        if (exported == nullptr) {
            refuse(object.c_str(), "rn_module_abi() returned null");
            continue;
        }
        // Magic and revision first, and out of a bounded copy: everything after those two
        // words is only at a known offset once the revision agrees, so nothing else is read
        // until they do.
        RNModuleAbi theirs{};
        memcpy(&theirs, exported, sizeof(uint32_t) * 2);
        if (theirs.magic != RN_MODULE_ABI_MAGIC) {
            refuse(object.c_str(), "rn_module_abi() returned something that is not an "
                                   "RNModuleAbi (bad magic)");
            continue;
        }
        if (theirs.revision != ours.revision) {
            refuse(object.c_str(),
                   "contract revision " + std::to_string(theirs.revision) +
                           " (module) != " + std::to_string(ours.revision) + " (runtime)");
            continue;
        }
        memcpy(&theirs, exported, sizeof(RNModuleAbi));
        if (const std::string why = incompatibility(ours, theirs, "runtime", "module"); !why.empty()) {
            refuse(object.c_str(), why + " [" + field(theirs.compiler) + ", " +
                                           field(theirs.stdlib) + "]");
            continue;
        }
        // And the two against each other. A sidecar that passed while the library it
        // describes would not have is the case check 1 exists to catch and check 2 exists
        // to notice when the file was swapped afterwards.
        if (const std::string why = incompatibility(theirs, claimed, "module", "sidecar"); !why.empty()) {
            refuse(object.c_str(), "its sidecar does not describe it: " + why);
            continue;
        }

        const size_t before = names_.size();
        registerWith(registrar_.get());
        const size_t added = names_.size() - before;
        if (added == 0) {
            // Not a refusal by itself - a module is allowed to register nothing - but it is
            // the shape of every failed registration too, so it is worth a line.
            LOG(WARNING) << "[modules] " << object << " registered no modules";
            continue;
        }
        std::string claimedNames;
        for (size_t i = before; i < names_.size(); ++i) {
            claimedNames += (i == before ? "" : ", ") + names_[i];
        }
        LOG(INFO) << "[modules] " << object << " -> " << claimedNames;
    }
}

}  // namespace facebook::react::webos
