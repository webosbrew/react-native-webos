#include "KeyInput.h"

#include <QtGui/QKeyEvent>
#include <QtQuick/QQuickWindow>

namespace facebook::react::webos {

KeyInput::KeyInput(QQuickWindow *window, Handler handler)
    : QObject(window), handler_(std::move(handler)) {
    window->installEventFilter(this);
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
        // Back is the remote's own button. webOS also sends Escape for it on some sets,
        // and Backspace is what the QPA plugin maps evdev's KEY_BACKSPACE to.
        case Qt::Key_Back:
        case Qt::Key_Escape:
        case Qt::Key_Backspace: return "Back";
        case Qt::Key_MediaPlay: return "Play";
        case Qt::Key_MediaPause: return "Pause";
        case Qt::Key_MediaStop: return "Stop";
        case Qt::Key_MediaNext: return "Next";
        case Qt::Key_MediaPrevious: return "Previous";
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
    if (keyEvent->isAutoRepeat()) {
        return QObject::eventFilter(watched, event);
    }

    const std::string name = keyName(keyEvent->key());
    if (name.empty()) {
        return QObject::eventFilter(watched, event);
    }

    handler_(name, pressed);
    // Not accepted: the app sees the key, and so does whatever else wants it. Swallowing
    // Back here would leave no way out of the app.
    return QObject::eventFilter(watched, event);
}

}  // namespace facebook::react::webos
