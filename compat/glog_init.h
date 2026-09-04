/*
 * Where this port's log lines go, declared for the one caller that has to start it.
 *
 * React Native's glog_init is Android-only - ReactAndroid/src/main/jni/first-party/
 * fbgloginit routes glog into Android's liblog - and it is reached from OnLoad.cpp, which
 * is JNI and does not exist here. ReactCommon links the target unconditionally all the
 * same, so this port has to provide one; glog_init.cpp is that, and app/main.cpp is what
 * calls it, because nothing else will.
 *
 * Upstream's header is fb/glog_init.h and declares facebook::gloginit::initialize. The
 * namespace here is facebook::react::gloginit, which is what this port has always called
 * it.
 */
#pragma once

namespace facebook::react::gloginit {

// Send glog - React Native's own logging, and this port's - to PmLog, and to stderr
// beside it. Idempotent and safe to call from either half of a compat binary; see the
// implementation for why only one of them ever will.
//
// `programName` is argv[0], for glog's own prefix. Null is tolerated.
void initialize(const char *programName);

}  // namespace facebook::react::gloginit
