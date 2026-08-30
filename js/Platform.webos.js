/**
 * Platform for webOS - the first piece of the JavaScript half of this platform.
 *
 * React Native's Libraries/Utilities/Platform.js is `export default from './Platform'`,
 * which Metro resolves per platform: Platform.android.js, Platform.ios.js, and now this.
 * With no such file the import resolves to itself, `Platform` is undefined, and the first
 * thing to touch `Platform.select` throws - which is exactly how far the bundle got before
 * this existed.
 *
 * The constants come from the native side eventually; for now they are static, and
 * isTV is the one that matters, since it changes how a good deal of RN's JS behaves.
 *
 * Two flags, and the pair is the point: `isTV` is true because this is a ten-foot device
 * driven by a remote, and `isWebOS` is true for the narrower questions where the make of
 * the television actually matters. There is no `isTVOS` - see below.
 */
'use strict';

const Platform = {
    __constants: null,
    OS: 'webos',

    get Version() {
        return this.constants.Version;
    },

    get constants() {
        if (this.__constants == null) {
            // TODO: from a PlatformConstants TurboModule, reading webOS's own
            // /var/run/nyx/os_info.json (webos_release, webos_manufacturing_version).
            this.__constants = {
                isTesting: false,
                reactNativeVersion: {major: 0, minor: 86, patch: 3, prerelease: null},
                Version: 6,
                Release: '6.5.2',
                Model: 'webOS TV',
                Manufacturer: 'LG',
            };
        }
        return this.__constants;
    },

    get isTesting() {
        return false;
    },

    get isDisableAnimations() {
        return false;
    },

    // Every webOS device this targets is a television, and RN's JS branches on it.
    // react-native-tvos reads this too, which is the whole reason its TV components behave
    // here without being told where they are.
    get isTV() {
        return true;
    },

    // Which television. isTV says "this is a ten-foot device, lay out for a remote";
    // isWebOS says "and it is this one", for the cases where that genuinely differs - a
    // luna call, an LG-specific key code, a workaround for a Qt version no other platform
    // has to think about.
    //
    // Deliberately NOT isTVOS, even though react-native-tvos defines it and an app ported
    // from Apple TV may check it. This is not tvOS: answering true would be a lie that
    // buys a few working branches and then sends the app down a path expecting UIKit
    // behaviour, Apple's focus engine and Apple's parallax - none of which exist here, and
    // all of which fail further from the cause than the honest `undefined` does. An app
    // that really means "TV" wants isTV, which is true; one that means "Apple TV" is
    // asking something whose right answer is no.
    get isWebOS() {
        return true;
    },

    get isVision() {
        return false;
    },

    // webos, then native, then default - React Native's own order - and then ios.
    //
    // That last step is a deliberate departure. React Native's contract says an unknown
    // platform with no `default` gets `undefined`, and by the letter of it that is correct.
    // In practice its own components are full of `Platform.select({ios, android})` with no
    // default at all - <Button> is one, which is why RNTester's button had no background
    // and no corner radius - and a platform that answers `undefined` to every one of those
    // is broken everywhere rather than in one place.
    //
    // iOS rather than Android because this platform is closer to it in the ways these
    // selects care about: no elevation, no material palette, no ripple. Falling back to
    // Android would ask for `elevation: 4`, which does nothing here, and paint everything
    // material blue.
    //
    // An app that wants something else says so - `webos` is checked first, and always wins.
    select(spec) {
        if ('webos' in spec) {
            return spec.webos;
        }
        if ('native' in spec) {
            return spec.native;
        }
        if ('default' in spec) {
            return spec.default;
        }
        return spec.ios;
    },
};

export default Platform;
