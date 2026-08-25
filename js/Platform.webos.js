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
    get isTV() {
        return true;
    },

    get isVision() {
        return false;
    },

    select(spec) {
        return 'webos' in spec
            ? spec.webos
            : 'native' in spec
              ? spec.native
              : spec.default;
    },
};

export default Platform;
