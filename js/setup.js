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
import * as React from 'react';
import * as NativeComponentRegistry from 'react-native/Libraries/NativeComponent/NativeComponentRegistry';
import {AppRegistry} from 'react-native';

import {AlertHost} from './Alert.webos';

NativeComponentRegistry.setRuntimeConfigProvider(() => ({
    native: false,
    verify: false,
}));

/**
 * Alert needs somewhere to draw.
 *
 * Alert.alert is imperative and can be called from anywhere, so its dialog cannot live in
 * an app's tree - and React Native's own Alert is native on the two platforms it supports,
 * with nothing at all behind it anywhere else. AppRegistry's wrapper is the hook React
 * Native provides for exactly this: it wraps every root, so an app gets the dialog without
 * writing a line, and an app that never raises one renders a single null.
 *
 * See js/Alert.webos.js for why this is React rather than the television's own dialog.
 */
AppRegistry.setWrapperComponentProvider(() => function WebOSRoot({children}) {
    return (
        <React.Fragment>
            {children}
            <AlertHost />
        </React.Fragment>
    );
});
