#include "CrashHandler.h"

#include <QtCore/QtGlobal>
#include <QtGui/QOpenGLContext>
#include "WebOSGL.h"

#include <glog/logging.h>

#include <dlfcn.h>
#include <signal.h>
#include <unwind.h>

#include <cstdio>
#include <cstring>
#include <cstdint>
#include <iomanip>
#include <ucontext.h>
#include <unistd.h>

namespace facebook::react::webos {

namespace {

// Walking the stack out of a signal handler.
//
// _Unwind_Backtrace rather than backtrace(3) or libunwind: it is in libgcc, which is
// already linked, and it reads the same .ARM.exidx tables the C++ exception machinery uses
// - so it works at -O2 with no frame pointers, which is exactly the build that crashes.
// backtrace(3) on armv7 without frame pointers returns one or two frames and stops.
//
// The unwind cannot always cross the signal trampoline back into the faulting function,
// which is why pc and lr are printed separately below: between them, the frame that
// actually failed is always named.
struct BacktraceState {
    void **frames;
    int count;
    int limit;
};

_Unwind_Reason_Code collectFrame(struct _Unwind_Context *context, void *argument) {
    auto *state = static_cast<BacktraceState *>(argument);
    const uintptr_t pc = _Unwind_GetIP(context);
    if (pc != 0) {
        if (state->count >= state->limit) {
            return _URC_END_OF_STACK;
        }
        state->frames[state->count++] = reinterpret_cast<void *>(pc);
    }
    return _URC_NO_REASON;
}

// Prints each frame as `module+0xoffset`, which is the form addr2line takes directly:
//
//   arm-webos-linux-gnueabi-addr2line -f -C -e build/app/rn-example 0x1234
//
// Resolving that by hand from /proc/self/maps is what every crash this port has seen cost,
// and the arithmetic is the part people get wrong.
void printBacktrace() {
    void *frames[32];
    BacktraceState state{frames, 0, 32};
    _Unwind_Backtrace(&collectFrame, &state);

    fprintf(stderr, "  backtrace (%d frames):\n", state.count);
    for (int i = 0; i < state.count; ++i) {
        Dl_info info{};
        if (dladdr(frames[i], &info) != 0 && info.dli_fname != nullptr) {
            const auto base = reinterpret_cast<uintptr_t>(info.dli_fbase);
            const auto address = reinterpret_cast<uintptr_t>(frames[i]);
            fprintf(stderr, "    #%-2d %p  %s+0x%lx", i, frames[i], info.dli_fname,
                    static_cast<unsigned long>(address - base));
            if (info.dli_sname != nullptr) {
                fprintf(stderr, "  %s", info.dli_sname);
            }
            fputc('\n', stderr);
        } else {
            fprintf(stderr, "    #%-2d %p\n", i, frames[i]);
        }
    }
}

// A crash on a television is a fault dialog and a gzipped core file nobody can read. This
// prints what addr2line needs instead: a backtrace, the faulting address, the link register
// - which names the caller when the pc is garbage - and where each library was loaded.
void reportCrash(int signalNumber, siginfo_t *info, void *rawContext) {
    auto *context = static_cast<ucontext_t *>(rawContext);
    fprintf(stderr, "\nsignal %d at %p\n", signalNumber, info->si_addr);
#if defined(__arm__)
    fprintf(stderr, "  pc = 0x%lx\n  lr = 0x%lx\n  sp = 0x%lx\n",
            static_cast<unsigned long>(context->uc_mcontext.arm_pc),
            static_cast<unsigned long>(context->uc_mcontext.arm_lr),
            static_cast<unsigned long>(context->uc_mcontext.arm_sp));
#endif
    printBacktrace();
    // Still printed, because a frame the unwinder could not attribute is still findable
    // by hand from the maps - and because a corrupted stack produces no backtrace at all.
    if (FILE *maps = fopen("/proc/self/maps", "r")) {
        char line[512];
        while (fgets(line, sizeof(line), maps) != nullptr) {
            if (strstr(line, "r-xp") != nullptr) {
                fputs(line, stderr);
            }
        }
        fclose(maps);
    }
    std::fflush(nullptr);
    _exit(1);
}

}  // namespace

void installCrashHandler() {
    // Not under a sanitizer. AddressSanitizer installs its own handler for the same
    // signals and reports far more than this one can - the freed object, the stack that
    // freed it, the stack that allocated it. Installing over it replaces a real diagnosis
    // with a backtrace, and worse, the two fight: ASan reports DEADLYSIGNAL, this handler
    // runs, faults again inside the fault, and the pair loop until the disk fills. That is
    // not hypothetical - it produced a 206-million-line log the first time.
#if defined(__SANITIZE_ADDRESS__)
    return;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
    return;
#endif
#endif
    struct sigaction action {};
    action.sa_sigaction = &reportCrash;
    action.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &action, nullptr);
    sigaction(SIGBUS, &action, nullptr);
    sigaction(SIGILL, &action, nullptr);
    sigaction(SIGABRT, &action, nullptr);
}

void reportOpenGLCapabilities() {
    if (!qEnvironmentVariableIsSet("RN_WEBOS_GL")) {
        return;
    }
    auto *context = QOpenGLContext::currentContext();
    if (context == nullptr) {
        LOG(INFO) << "[gl] no current context";
        return;
    }
    const gl::Functions *gl = gl::functions();
    if (gl == nullptr) {
        LOG(INFO) << "[gl] no GL entry points";
        return;
    }
    auto str = [gl](GLenum name) {
        const auto *value = reinterpret_cast<const char *>(gl->GetString(name));
        return value != nullptr ? value : "?";
    };
    LOG(INFO) << "[gl] vendor   " << str(GL_VENDOR);
    LOG(INFO) << "[gl] renderer " << str(GL_RENDERER);
    LOG(INFO) << "[gl] version  " << str(GL_VERSION);
    LOG(INFO) << "[gl] glsl     " << str(GL_SHADING_LANGUAGE_VERSION);

    auto limit = [gl](GLenum name, const char *label) {
        GLint value = 0;
        gl->GetIntegerv(name, &value);
        LOG(INFO) << "[gl] " << std::left << std::setw(28) << label << " " << value;
    };
    limit(GL_MAX_FRAGMENT_UNIFORM_VECTORS, "max fragment uniform vectors");
    limit(GL_MAX_VERTEX_UNIFORM_VECTORS, "max vertex uniform vectors");
    limit(GL_MAX_VARYING_VECTORS, "max varying vectors");
    limit(GL_MAX_TEXTURE_SIZE, "max texture size");
    limit(GL_MAX_TEXTURE_IMAGE_UNITS, "max texture image units");

    // The extensions this port has an actual question about, named so the answer is
    // unambiguous, and then the whole list for anything asked later.
    //
    // What the up7560 answered (Mali-G52, OpenGL ES 3.2, driver r23p0): the framebuffer
    // fetch this port went looking for is absent in its EXT spelling and present in ARM's,
    // and - the useful part - KHR_blend_equation_advanced is there, which does the whole
    // job in fixed function without reading the destination in a shader at all. See
    // platform/WebOSBlendMode.h.
    static const char *wanted[] = {
            "GL_KHR_blend_equation_advanced",       // the fifteen CSS blend modes, fixed function
            "GL_KHR_blend_equation_advanced_coherent",  // ... without a barrier between draws
            "GL_EXT_blend_minmax",                  // darken and lighten, when the above is absent
            "GL_EXT_shader_framebuffer_fetch",      // read the destination in a shader; the
            "GL_ARM_shader_framebuffer_fetch",      // ... fallback routes, in three spellings
            "GL_NV_shader_framebuffer_fetch",
            "GL_EXT_shader_pixel_local_storage",
            "GL_OES_standard_derivatives",          // fwidth(), which the SDFs avoid needing
            "GL_OES_texture_npot",
            "GL_OES_packed_depth_stencil",
    };
    for (const char *name : wanted) {
        LOG(INFO) << "[gl] " << std::left << std::setw(42) << name << " "
                  << (context->hasExtension(QByteArray(name)) ? "yes" : "NO");
    }
    LOG(INFO) << "[gl] all extensions: " << str(GL_EXTENSIONS);
    std::fflush(nullptr);
}

}  // namespace facebook::react::webos
