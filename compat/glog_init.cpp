// React Native's glog_init is Android-only - ReactAndroid/src/main/jni/first-party/
// fbgloginit routes glog into Android's liblog - but ReactCommon links the target
// unconditionally. This is the webOS stand-in.
//
// TODO: route glog into PmLog, the way every other webOS component logs, so that
// `PmLogCtl set <context> debug` works on RN's own output.
namespace facebook::react::gloginit {

void initialize() {}

}  // namespace facebook::react::gloginit
