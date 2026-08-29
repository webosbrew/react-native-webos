/*
 * React Native's two threading seams, answered with Qt's event loop.
 *
 * React Native normally runs JavaScript on a thread of its own and marshals mounting back
 * to the UI thread. This port does not: JavaScript runs on the Qt main thread, so mounting
 * needs no marshalling at all. On a television that is the right trade - one window, one
 * surface, nothing else competing for the thread - and it removes a whole class of bug
 * before it can happen. If a JS thread is ever wanted, this is the file that changes.
 */
#pragma once

#include <QtCore/QCoreApplication>
#include <QtCore/QEvent>
#include <QtCore/QObject>
#include <QtCore/QTimer>

#include <cxxreact/MessageQueueThread.h>
#include <react/runtime/PlatformTimerRegistry.h>

#include <functional>

#include <QtCore/QPointer>
#include <QtCore/QTimerEvent>
#include <unordered_map>
#include <utility>

namespace facebook::react::webos {

// Posted to the main thread and run when the event loop gets to it. A QEvent subclass
// rather than QMetaObject::invokeMethod with a functor, because this needs no moc and no
// meta-object machinery - and the fewer Qt symbols this binary needs, the further back the
// firmware floor can go.
class RunnableEvent : public QEvent {
public:
    static QEvent::Type type() {
        static const auto registered = static_cast<QEvent::Type>(QEvent::registerEventType());
        return registered;
    }

    explicit RunnableEvent(std::function<void()> &&runnable)
        : QEvent(type()), runnable_(std::move(runnable)) {}

    void run() { runnable_(); }

private:
    std::function<void()> runnable_;
};

// A single-shot timer without QTimer::singleShot.
//
// The functor overload of QTimer::singleShot calls QTimer::singleShotImpl, which arrived in
// Qt 5.4 - so webOS 1 does not have it, and the older overloads take a SLOT() name, which
// needs moc, which this port does not run. timerEvent is a plain virtual rather than a
// slot, so a QObject that starts a timer and overrides it needs no meta-object machinery at
// all and works on every Qt back to 4.
//
// The context object is watched rather than merely captured: a timer outliving the thing it
// was going to touch is the whole reason QTimer::singleShot takes a receiver, and a
// QPointer gives the same guarantee here.
class SingleShot : public QObject {
public:
    static void call(int milliseconds, QObject *context, std::function<void()> &&function) {
        auto *shot = new SingleShot(context, std::move(function));
        shot->id_ = shot->startTimer(milliseconds);
    }

protected:
    void timerEvent(QTimerEvent *event) override {
        if (event->timerId() != id_) {
            return;
        }
        killTimer(id_);
        // Copied out before running: the callback may delete this object's parent, and a
        // std::function that deletes itself while executing is undefined.
        const std::function<void()> function = function_;
        const bool alive = !watched_.isNull() || context_ == nullptr;
        deleteLater();
        if (alive) {
            function();
        }
    }

private:
    SingleShot(QObject *context, std::function<void()> &&function)
        : QObject(context), context_(context), watched_(context),
          function_(std::move(function)) {}

    QObject *context_;
    QPointer<QObject> watched_;
    std::function<void()> function_;
    int id_{0};
};

class QtMessageQueueThread : public QObject, public MessageQueueThread {
public:
    void runOnQueue(std::function<void()> &&runnable) override {
        QCoreApplication::postEvent(this, new RunnableEvent(std::move(runnable)));
    }

    // Callers are already on this thread, so "sync" is just a call.
    void runOnQueueSync(std::function<void()> &&runnable) override { runnable(); }

    void quitSynchronous() override {}

protected:
    bool event(QEvent *event) override {
        if (event->type() == RunnableEvent::type()) {
            static_cast<RunnableEvent *>(event)->run();
            return true;
        }
        return QObject::event(event);
    }
};

// setTimeout and friends, as Qt timers. React Native hands out its own IDs, so this keeps
// a map from those to QTimers rather than trying to make the two numbering schemes agree.
class QtTimerRegistry : public QObject, public PlatformTimerRegistry {
public:
    using Callback = std::function<void(uint32_t)>;

    void setCallback(Callback callback) { callback_ = std::move(callback); }

    void createTimer(uint32_t timerID, double delayMS) override { start(timerID, delayMS, false); }

    void createRecurringTimer(uint32_t timerID, double delayMS) override {
        start(timerID, delayMS, true);
    }

    void deleteTimer(uint32_t timerID) override {
        auto found = timers_.find(timerID);
        if (found != timers_.end()) {
            found->second->stop();
            found->second->deleteLater();
            timers_.erase(found);
        }
    }

private:
    void start(uint32_t timerID, double delayMS, bool recurring) {
        deleteTimer(timerID);
        auto *timer = new QTimer(this);
        timer->setSingleShot(!recurring);
        timer->setInterval(static_cast<int>(delayMS));
        QObject::connect(timer, &QTimer::timeout, this, [this, timerID, recurring]() {
            if (!recurring) {
                timers_.erase(timerID);
            }
            if (callback_) {
                callback_(timerID);
            }
        });
        timers_.emplace(timerID, timer);
        timer->start();
    }

    std::unordered_map<uint32_t, QTimer *> timers_;
    Callback callback_;
};

}  // namespace facebook::react::webos
