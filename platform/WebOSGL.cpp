#include "WebOSGL.h"

#include <dlfcn.h>

#include <cstdio>

#include <glog/logging.h>

namespace facebook::react::webos::gl {

namespace {

// RTLD_DEFAULT searches everything already loaded, in load order, which is how the process
// finds the GL its own Qt is using without having to know its name. Naming it would be a
// guess: libGLESv2.so.2 on a television, libGL.so.1 on a desktop, and neither is this
// file's business.
template <typename Fn>
bool resolve(Fn &slot, const char *name) {
    slot = reinterpret_cast<Fn>(dlsym(RTLD_DEFAULT, name));
    if (slot == nullptr) {
        LOG(WARNING) << "[gl] " << name << " is not in this process - no direct GL";
        return false;
    }
    return true;
}

}  // namespace

const Functions *functions() {
    // Resolved once. The GL library cannot be swapped underneath a running process, so
    // there is nothing to invalidate - unlike the extension checks elsewhere, which are
    // per-context because a scene graph may build a second one.
    static Functions table{};
    static const bool ok = [] {
        return resolve(table.ActiveTexture, "glActiveTexture") &&
               resolve(table.BindFramebuffer, "glBindFramebuffer") &&
               resolve(table.BindTexture, "glBindTexture") &&
               resolve(table.BlendEquation, "glBlendEquation") &&
               resolve(table.BlendFunc, "glBlendFunc") &&
               resolve(table.Disable, "glDisable") &&
               resolve(table.DrawArrays, "glDrawArrays") &&
               resolve(table.Enable, "glEnable") &&
               resolve(table.GetIntegerv, "glGetIntegerv") &&
               resolve(table.GetString, "glGetString") &&
               resolve(table.IsEnabled, "glIsEnabled") &&
               resolve(table.TexParameteri, "glTexParameteri") &&
               resolve(table.Viewport, "glViewport");
    }();
    return ok ? &table : nullptr;
}

}  // namespace facebook::react::webos::gl
