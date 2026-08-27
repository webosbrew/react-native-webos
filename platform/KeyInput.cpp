#include "KeyInput.h"

#include <QtCore/QtGlobal>
#include <cstdio>
#include <QtGui/QKeyEvent>
#include <QtQuick/QQuickWindow>

namespace facebook::react::webos {

KeyInput::KeyInput(QQuickWindow *window, Handler handler)
    : QObject(window), handler_(std::move(handler)) {
    window->installEventFilter(this);
}

// LG's Qt carries key codes of its own for the buttons no desktop keyboard has, in a
// vendor range above Qt's. They are not in any header the NDK ships, but the television
// states them itself, in the keyboard map its compositor loads:
//
//     /usr/share/X11/xkb/symbols/lg_vndr/remotes
//     key <IR_KEY_BACK>  { [ 0x01200003 ] };  // Qt::Key_webOS_Back
//
// Reading them off the device rather than guessing is the difference between Back working
// and LSM putting "Do you want to exit the app?" on screen because nothing claimed the key.
enum WebOSKey {
    KeyWebOSExit = 0x01200001,
    KeyWebOSInfo = 0x01200002,
    KeyWebOSBack = 0x01200003,
    KeyWebOSSettings = 0x01200004,
    KeyWebOSRed = 0x01200011,
    KeyWebOSGreen = 0x01200012,
    KeyWebOSYellow = 0x01200013,
    KeyWebOSBlue = 0x01200014,
    KeyWebOSChannelUp = 0x01200021,
    KeyWebOSChannelDown = 0x01200022,
    KeyWebOSTVGuide = 0x01200039,
};

bool KeyInput::isDirectional(int qtKey) {
    return qtKey == Qt::Key_Up || qtKey == Qt::Key_Down || qtKey == Qt::Key_Left ||
           qtKey == Qt::Key_Right;
}

std::string KeyInput::keyName(int qtKey) {
    switch (qtKey) {
        case Qt::Key_Up: return "ArrowUp";
        case Qt::Key_Down: return "ArrowDown";
        case Qt::Key_Left: return "ArrowLeft";
        case Qt::Key_Right: return "ArrowRight";
        case Qt::Key_Return:
        case Qt::Key_Enter:
        case Qt::Key_Select: return "Enter";
        // Back is the remote's own button, and on a television it arrives as
        // Key_webOS_Back - not Qt::Key_Back, which is a browser's back button. The other
        // three are what a keyboard sends when developing against the same code.
        case KeyWebOSBack:
        case Qt::Key_Back:
        case Qt::Key_Escape:
        case Qt::Key_Backspace: return "Back";
        case Qt::Key_MediaPlay: return "Play";
        case Qt::Key_MediaPause: return "Pause";
        case Qt::Key_MediaStop: return "Stop";
        case Qt::Key_MediaNext: return "Next";
        case Qt::Key_MediaPrevious: return "Previous";
        case Qt::Key_AudioRewind: return "Rewind";
        case Qt::Key_AudioForward: return "FastForward";
        // The rest of the remote, under webOS' own names, for an app that wants them.
        // Exit is listed to be named in a log, not to be acted on - the key mask leaves it
        // with LSM, and a viewer's way out of an app is not an app's to take.
        case KeyWebOSExit: return "Exit";
        case KeyWebOSInfo: return "Info";
        case KeyWebOSSettings: return "Settings";
        case KeyWebOSRed: return "Red";
        case KeyWebOSGreen: return "Green";
        case KeyWebOSYellow: return "Yellow";
        case KeyWebOSBlue: return "Blue";
        case KeyWebOSChannelUp: return "ChannelUp";
        case KeyWebOSChannelDown: return "ChannelDown";
        case KeyWebOSTVGuide: return "Guide";
        default: break;
    }
    if (qtKey >= Qt::Key_0 && qtKey <= Qt::Key_9) {
        return std::string(1, static_cast<char>('0' + (qtKey - Qt::Key_0)));
    }
    return {};
}

bool KeyInput::eventFilter(QObject *watched, QEvent *event) {
    const bool pressed = event->type() == QEvent::KeyPress;
    if (!pressed && event->type() != QEvent::KeyRelease) {
        return QObject::eventFilter(watched, event);
    }

    auto *keyEvent = static_cast<QKeyEvent *>(event);
    // Held keys repeat, but only the directional ones.
    //
    // Holding a direction to travel a long list is how every television is driven, and
    // dropping auto-repeat outright meant one press per press - a list of forty rows took
    // forty presses. Holding OK is the opposite: a repeat there fires onPress again and
    // again, so a held button submits a form several times, which no remote-driven UI
    // expects. Every other key follows OK rather than the arrows, because none of them is
    // a thing anyone holds down on purpose.
    if (keyEvent->isAutoRepeat() && !isDirectional(keyEvent->key())) {
        return QObject::eventFilter(watched, event);
    }

    // Every key the window is given, named or not. What reaches an app is decided by the
    // shell's key mask rather than by anything here, so "the app never saw it" and "the app
    // ignored it" are worth being able to tell apart - and a key with no name at all is the
    // usual reason a remote button appears to do nothing.
    if (qEnvironmentVariableIsSet("RN_WEBOS_KEYS")) {
        fprintf(stderr, "[key] qt 0x%X -> %s (%s)\n", keyEvent->key(),
                keyName(keyEvent->key()).empty() ? "(unnamed)" : keyName(keyEvent->key()).c_str(),
                pressed ? "down" : "up");
    }

    const std::string name = keyName(keyEvent->key());
    if (name.empty()) {
        return QObject::eventFilter(watched, event);
    }

    if (handler_(name, pressed)) {
        // Accepted, so the shell does not act on it too. Only ever true for a key the app
        // said it wanted; anything else falls through, and Home is never ours to take.
        event->accept();
        return true;
    }
    return QObject::eventFilter(watched, event);
}

}  // namespace facebook::react::webos
