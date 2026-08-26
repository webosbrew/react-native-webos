// The part of a webOS window that Qt has no API for: which remote keys it gets.
//
// LSM hands a surface only the keys that surface has asked for, through
// wl_webos_shell_surface.set_key_mask. Ask for nothing and the arrow keys never arrive -
// they open the launcher bar instead, which looks exactly like an app that ignores its
// remote. Qt's own QWindow has no notion of this, and the plugin that does - LG's
// wayland QPA - keeps it in libwebos-platform-interface, whose headers are not public.
//
// Rather than reconstruct those classes, this calls the three functions it needs by
// their mangled names, with the object pointer passed explicitly. That is all a C++
// non-static member call is on ARM: `this` in r0, arguments after it. Nothing here
// declares WebOSPlatform, WebOSShell or WebOSShellSurface, so nothing here can get
// their layout, their vtable order or their base classes wrong - the three pointers
// stay opaque from beginning to end.
//
// Availability, from the firmware dumps, of libwebos-platform-interface.so.1:
//
//   instance(), shell(), shellSurfaceFor()   every release, webOS 1.2 to 11.2
//   setKeyMask(QFlags<KeyMask>)              webOS 2.2.3 onwards; 1.2 has no key mask
//                                            API at all and 1.4 takes a bare enum
//
// Hence the weak declaration on the last one: on a webOS 1.2 set the loader binds it to
// null, the call is skipped, and the app runs without arrow keys rather than not at all.

#ifndef WEBOS_SHELL_H
#define WEBOS_SHELL_H

#include <QString>
#include <QVariant>
#include <QWindow>

namespace webos {

extern "C" {

// WebOSPlatform *WebOSPlatform::instance()  - static, so no object pointer
void *platform_instance() __asm__("_ZN13WebOSPlatform8instanceEv");

// WebOSShell *WebOSPlatform::shell()
void *platform_shell(void *platform) __asm__("_ZN13WebOSPlatform5shellEv");

// WebOSShellSurface *WebOSShell::shellSurfaceFor(QWindow *)
void *shell_surface_for(void *shell, QWindow *window)
        __asm__("_ZN10WebOSShell15shellSurfaceForEP7QWindow");

// void WebOSShellSurface::setProperty(const QString &, const QVariant &)
//
// The surface's properties are how LSM is told what it is looking at, and "appId" is the
// one that matters: without it the surface belongs to no application, and SAM gives up
// waiting for the app to finish loading. Present on every release, 1.2 included.
void shell_surface_set_property(void *surface, const QString &name, const QVariant &value)
        __asm__("_ZN17WebOSShellSurface11setPropertyERK7QStringRK8QVariant");

// void WebOSShellSurface::setKeyMask(QFlags<WebOSShellSurface::KeyMask>)
//
// QFlags is a class holding one int, trivially copyable, so it arrives in a register
// exactly like the unsigned it wraps.
void shell_surface_set_key_mask(void *surface, unsigned int mask)
        __asm__("_ZN17WebOSShellSurface10setKeyMaskE6QFlagsINS_7KeyMaskEE")
        __attribute__((weak));

}  // extern "C"

// The bits are wl_webos_shell_surface's own - see wayland-webos-shell-client-protocol.h
// in the NDK, which is the protocol this eventually turns into.
enum KeyMask {
    KeyMaskHome = 1,
    KeyMaskBack = 2,
    KeyMaskExit = 4,
    KeyMaskLeft = 8,
    KeyMaskRight = 16,
    KeyMaskUp = 32,
    KeyMaskDown = 64,
    KeyMaskOk = 128,
    // Everything except the three above it: what the system considers an app's business.
    // Home, Back and Exit stay with LSM, which is why Back still closes the card.
    KeyMaskDefault = 0xFFFFFFF8u,
};

// The shell surface behind a QWindow, or null when there is none: a window that has not
// been created yet, or a Qt without LG's plugin. QWindow::create() is enough to make one -
// the window does not have to be visible.
inline void *shellSurface(QWindow *window) {
    void *platform = platform_instance();
    if (!platform) {
        return nullptr;
    }
    void *shell = platform_shell(platform);
    if (!shell) {
        return nullptr;
    }
    return shell_surface_for(shell, window);
}

// Tells LSM which application this window belongs to. Qt sets an app id of its own accord -
// QWaylandWlShellSurface::setAppId, from QGuiApplication::desktopFileName() or the
// executable name - but neither is the webOS app id, and LSM ends up filing the surface
// under an empty one. Nothing in the platform reads the APPID the launcher exports, so the
// app has to pass it on itself.
inline bool setAppId(QWindow *window, const QString &appId) {
    void *surface = shellSurface(window);
    if (!surface) {
        return false;
    }
    shell_surface_set_property(surface, QString::fromLatin1("appId"), QVariant(appId));
    return true;
}

// Claims a key that LSM would otherwise answer itself.
//
// Two mechanisms exist for this and only one of them works. `set_key_mask` is the newer
// wl_webos_shell protocol request, and its own description in webos-shell.xml says it
// "will eventually replace the string property based key filtering" - eventually being the
// operative word: a television accepts the request, reports success, and goes on showing
// "Do you want to exit the app?" when Back is pressed. The string property below is what
// every shipping webOS app actually uses, SDL's webOS video driver included.
//
// Back and Exit are the two worth claiming. Home is not: a viewer's way out of an app is
// not an app's to take, and an app that takes it is an app that can trap someone.
inline bool setAccessPolicyKey(QWindow *window, const QString &key, bool claimed) {
    void *surface = shellSurface(window);
    if (!surface) {
        return false;
    }
    shell_surface_set_property(surface, QStringLiteral("_WEBOS_ACCESS_POLICY_KEYS_") + key,
                               QVariant(claimed ? QStringLiteral("true")
                                                : QStringLiteral("false")));
    return true;
}

// Asks LSM for `mask` on this window's surface. False when there is no shell surface, and
// when the TV is too old to have the call at all.
inline bool setKeyMask(QWindow *window, unsigned int mask) {
    if (!shell_surface_set_key_mask) {
        return false;
    }
    void *surface = shellSurface(window);
    if (!surface) {
        return false;
    }
    shell_surface_set_key_mask(surface, mask);
    return true;
}

}  // namespace webos

#endif  // WEBOS_SHELL_H
