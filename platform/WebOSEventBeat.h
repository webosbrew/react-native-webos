/*
 * The beat Fabric flushes events on.
 *
 * `EventBeat::request()` does not deliver anything - it sets a flag. `induce()` is what
 * turns that flag into a scheduled callback, and it is protected, because the platform is
 * expected to call it at the one moment it knows about: just before a frame is drawn. iOS
 * does it before the run loop sleeps, Android from Choreographer.
 *
 * Miss this and events are enqueued and never delivered. Nothing fails, nothing is logged;
 * onFocus simply never fires, and the app looks like it ignored the remote.
 */
#pragma once

#include <react/renderer/core/EventBeat.h>

namespace facebook::react::webos {

class WebOSEventBeat : public EventBeat {
public:
    using EventBeat::EventBeat;

    // Called once a frame by ReactHost::tick.
    void beat() const { induce(); }
};

}  // namespace facebook::react::webos
