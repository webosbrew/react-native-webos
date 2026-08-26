/**
 * RCTNetworking for webOS - what XMLHttpRequest, and therefore fetch, actually calls.
 *
 * Another module React Native has only in platform-specific form:
 * `Libraries/Network/RCTNetworking.js` is `import RCTNetworking from './RCTNetworking'`,
 * which resolves to `.android` or `.ios` and, on a platform with neither, to itself.
 *
 * The shape below is the same as those two, because it is dictated by XMLHttpRequest at
 * the other end: send a request, get an id back, then receive progress as events. What is
 * webOS' own is where those events come from - platform/Networking.cpp pushes them through
 * RCTDeviceEventEmitter, which is why the emitter here is constructed without a module.
 */
import NativeEventEmitter from 'react-native/Libraries/EventEmitter/NativeEventEmitter';
import convertRequestBody from 'react-native/Libraries/Network/convertRequestBody';
import NativeNetworking from 'react-native/src/private/specs_DEPRECATED/modules/NativeNetworkingAndroid';

function convertHeadersMapToArray(headers) {
    const headerArray = [];
    for (const name in headers) {
        headerArray.push([name, headers[name]]);
    }
    return headerArray;
}

let nextRequestId = 1;

// Null, deliberately: the events arrive as plain device events from the C++ side rather
// than through a native module's own emitter, so there is no module to subscribe to.
const emitter = new NativeEventEmitter(null);

const RCTNetworking = {
    addListener(eventType, listener, context) {
        return emitter.addListener(eventType, listener, context);
    },

    sendRequest(
        method,
        trackingName,
        url,
        headers,
        data,
        responseType,
        incrementalUpdates,
        timeout,
        callback,
        withCredentials,
    ) {
        const body = convertRequestBody(data);
        if (body && body.formData) {
            body.formData = body.formData.map(part => ({
                ...part,
                headers: convertHeadersMapToArray(part.headers),
            }));
        }
        const requestId = nextRequestId++;
        NativeNetworking.sendRequest(
            method,
            url,
            requestId,
            convertHeadersMapToArray(headers),
            {...body, trackingName},
            responseType,
            incrementalUpdates,
            timeout,
            withCredentials,
        );
        callback(requestId);
    },

    abortRequest(requestId) {
        NativeNetworking.abortRequest(requestId);
    },

    clearCookies(callback) {
        NativeNetworking.clearCookies(callback);
    },
};

export default RCTNetworking;
