/**
 * Platform setup, imported before anything else in an app's entry point.
 *
 * React Native exports NativeComponentRegistry.setRuntimeConfigProvider for platforms to
 * call, and calls it from nowhere itself - Android and iOS get it from their own JS
 * layers. Without it, `getRuntimeConfig == null` means "static view configs are
 * disabled", so every host component is resolved by native reflection through
 * UIManager.getViewManagerConfig, which a bridgeless platform does not answer. The first
 * <View> then dies with "Cannot read property 'bubblingEventTypes' of undefined".
 *
 * `native: false` says: trust the view config the component provides, do not go asking
 * the native side for one. `verify: false` skips the development-time comparison between
 * the two.
 */
import * as NativeComponentRegistry from 'react-native/Libraries/NativeComponent/NativeComponentRegistry';

NativeComponentRegistry.setRuntimeConfigProvider(() => ({
    native: false,
    verify: false,
}));
