/*
 * The remote control, as React Native events.
 *
 * A television is a focus-driven device: there is no pointer, and everything happens
 * through five keys and a Back button. React Native has no standard for this - react-native-tvos
 * routes TV keys through its own handler, and core React Native has nothing - so this
 * emits through `RCTDeviceEventEmitter`, which is the one channel every React Native app
 * can already listen on without a custom module:
 *
 *     import {DeviceEventEmitter} from 'react-native';
 *     DeviceEventEmitter.addListener('webosKey', ({key}) => ...);
 *
 * Keys arrive as Qt key events on the window, which is what LG's QPA plugin turns the
 * remote's evdev codes into - but only for the keys the shell surface's key mask lets
 * through, which is why app/main.cpp sets it.
 */
#pragma once

#include <QtCore/QObject>

#include <functional>
#include <string>
#include <unordered_set>

class QKeyEvent;
class QQuickWindow;

namespace facebook::react::webos {

// Watches a window's key events and reports them by name. Installed as an event filter so
// that no item has to hold focus for keys to arrive - on a TV the app *is* the focus.
class KeyInput : public QObject {
public:
    // Returns whether the key was consumed. Back is the one that matters: an app with a
    // BackHandler subscription answers true and the shell never sees the press, which is
    // what lets Back pop a screen instead of leaving the app.
    using Handler = std::function<bool(const std::string &key, bool pressed)>;

    KeyInput(QQuickWindow *window, Handler handler);

    // Qt::Key to the name React Native sees. Names follow the web's KeyboardEvent.key
    // where one exists - ArrowUp, Enter, Backspace - because that is what a JavaScript
    // developer will guess, and webOS' own names for the rest.
    static std::string keyName(int qtKey);

    // Whether a held key should keep firing. Directions do; everything else does not.
    static bool isDirectional(int qtKey);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    Handler handler_;
    // Which Qt keys are down right now, so that a repeat can be recognised as one.
    // QKeyEvent::isAutoRepeat() answers false for every repeat this platform delivers -
    // see the long note in eventFilter - so a key arriving pressed while it is already in
    // here is the only definition of "repeat" available to us.
    std::unordered_set<int> pressedKeys_;
};

}  // namespace facebook::react::webos
