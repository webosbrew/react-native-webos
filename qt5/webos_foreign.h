/*
 * The video plane, as Qt sees it.
 *
 * Video on a webOS television is not drawn by the app. It is decoded into a hardware plane
 * that the compositor puts *behind* the app's surface, and the app's part is to say which
 * rectangle of itself the video belongs in. wl_webos_foreign is the protocol for that, and
 * `libwebos-platform-interface` wraps it for Qt - so a QQuickItem can own a video region
 * without this port binding wayland directly or linking SDL.
 *
 * Two halves, and the distinction matters:
 *
 *   export   a region of *this* app's surface is declared as somewhere foreign content can
 *            go, and given a window id. The id is what the media pipeline is told to render
 *            into - it travels inside the load payload, because setWindowId did not exist
 *            before webOS 6.4.
 *   import   that window id is taken back and a punch-through is *requested*, which is what
 *            makes the compositor cut a hole through this surface for that region.
 *
 * The second half is why an app does not have to be transparent to show video. SDL's webOS
 * driver clears its whole surface to RGBA(0,0,0,0), which it can afford because it owns the
 * screen; a React Native app draws a UI over everything and cannot. The hole is per-region
 * and asked for, not a property of the window.
 *
 * webOS 5 and later. `WebOSExported` and `WebOSImported` are absent from webOS 4 and
 * earlier - which is the same story as the key mask in webos_shell.h - so every symbol here
 * is weak and callers check.
 */
#ifndef WEBOS_FOREIGN_H
#define WEBOS_FOREIGN_H

#include <QtGui/QRegion>
#include <QString>
#include <QWindow>

namespace webos {

// wl_webos_foreign_webos_exported_type, from the protocol. The comments are the protocol's
// own: a video object is what a decoder writes into, and an opaque object is one the
// compositor must always punch through for.
enum ExportedType {
    ExportedVideoObject = 0,
    ExportedSubtitleObject = 1,
    ExportedTransparentObject = 2,
    ExportedOpaqueObject = 3,
};

extern "C" {

// WebOSForeign *WebOSPlatform::webOSForeign()
void *platform_foreign(void *platform) __asm__("_ZN13WebOSPlatform12webOSForeignEv")
        __attribute__((weak));

// WebOSExported *WebOSForeign::export_element(QWindow *, WebOSForeign::WebOSExportedType)
//
// Returns the object rather than taking one to fill in, so nothing here has to know
// sizeof(WebOSExported) - which is a QObject with a d-pointer and no public definition.
void *foreign_export_element(void *foreign, QWindow *window, int type)
        __asm__("_ZN12WebOSForeign14export_elementEP7QWindowNS_17WebOSExportedTypeE")
        __attribute__((weak));

// WebOSImported *WebOSForeign::import_element(const QString &, WebOSForeign::WebOSExportedType)
void *foreign_import_element(void *foreign, const QString &windowId, int type)
        __asm__("_ZN12WebOSForeign14import_elementERK7QStringNS_17WebOSExportedTypeE")
        __attribute__((weak));

// void WebOSExported::setExportedWindow(const QRegion &source, const QRegion &destination)
//
// source is the picture's own size, destination is where it goes on screen. Both are
// regions rather than rects because the protocol says so; a single-rectangle region is
// what every caller passes.
void exported_set_window(void *exported, const QRegion &source, const QRegion &destination)
        __asm__("_ZN13WebOSExported17setExportedWindowERK7QRegionS2_")
        __attribute__((weak));

// QString WebOSExported::getWindowId()
//
// Declared returning QString rather than taking an out-parameter, because that is what it
// is: a class returned by value goes through a hidden pointer on ARM, and letting the
// compiler see the real return type is what makes the call agree with the member function
// it stands in for. Writing `void f(void*, QString*)` instead would put the arguments in
// the wrong registers and corrupt the stack quietly.
QString exported_get_window_id(void *exported) __asm__("_ZN13WebOSExported11getWindowIdEv")
        __attribute__((weak));

// void WebOSExported::setCropRegion(const QRegion &original, const QRegion &source,
//                                   const QRegion &destination)
void exported_set_crop(void *exported, const QRegion &original, const QRegion &source,
                       const QRegion &destination)
        __asm__("_ZN13WebOSExported13setCropRegionERK7QRegionS2_S2_")
        __attribute__((weak));

// void WebOSExported::setProperty(const QString &, const QString &)
void exported_set_property(void *exported, const QString &name, const QString &value)
        __asm__("_ZN13WebOSExported11setPropertyERK7QStringS2_") __attribute__((weak));

// void WebOSExported::destroy()
void exported_destroy(void *exported) __asm__("_ZN13WebOSExported7destroyEv")
        __attribute__((weak));

// void WebOSImported::requestPunchThrough(const QString &context)
//
// The hole. `context` names what is being punched through to - "video" for the main plane -
// and an empty string asks for the default.
void imported_request_punch_through(void *imported, const QString &context)
        __asm__("_ZN13WebOSImported19requestPunchThroughERK7QString") __attribute__((weak));

// void WebOSImported::destroy()
void imported_destroy(void *imported) __asm__("_ZN13WebOSImported7destroyEv")
        __attribute__((weak));

}  // extern "C"

// Whether this television has the protocol at all. False on webOS 4 and earlier, where the
// answer is ACB - a different API that LG removed at webOS 5, so supporting both means
// supporting two.
inline bool foreignSupported() {
    return platform_foreign != nullptr && foreign_export_element != nullptr &&
           exported_set_window != nullptr;
}

}  // namespace webos

#endif  // WEBOS_FOREIGN_H
