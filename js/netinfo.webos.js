/**
 * @react-native-community/netinfo, over the television's own connection manager.
 *
 * This is the package an app imports when it wants to know whether it is online, and until
 * now this port had nothing behind it at all. Running Amazon's vega-tv-interfaces-sample
 * needed @amazon-devices/keplerscript-netmgr-lib shimmed, and a shim with no source under
 * it can only lie: that one reported a connected ethernet interface and never changed, so
 * an app with a "no network" state could never reach it and an app that retries on
 * reconnect never would. This file exists so that nothing here has to invent an answer.
 *
 * WHERE THE ANSWER COMES FROM. platform/NetInfo.cpp subscribes to
 * luna://com.webos.service.connectionmanager/getStatus and carries every payload here
 * unaltered - see that file for the payload, the citation, and why that service name.
 * connman pushes on every change, so this module never polls.
 *
 * WHAT IS MAPPED ONTO WHAT, and it matters that this is the only place it happens:
 *
 *   type              'ethernet' when wired.state is "connected", 'wifi' when wifi.state
 *                     is, 'none' when neither, 'unknown' before the first status and when
 *                     there is no bus to ask.
 *   isConnected       true when either interface is "connected". null - NOT false - when
 *                     nothing is known yet: false means "I asked and the answer is no",
 *                     and an app that hides its content on a falsy isConnected must not be
 *                     told that by a module that has not asked.
 *   isInternetReachable
 *                     the top-level `isInternetConnectionAvailable` boolean, which is
 *                     exactly the distinction NetInfo draws: connman reports a set that is
 *                     on a router but behind a captive portal as connected with no
 *                     internet. Where that field is absent the chosen interface's
 *                     `onInternet` is used, which is the STRING "yes" or "no". Where
 *                     neither is present it is null, because no JavaScript reachability
 *                     probe runs here (see `configure` below).
 *   details           ipAddress and subnet from the interface, plus ssid for wifi. The
 *                     fields connman does not report - bssid, strength, frequency, link
 *                     speeds - are present and null rather than absent, so that an app
 *                     reading details.strength gets null instead of a TypeError.
 *
 * WHAT IS NOT HERE, said plainly rather than stubbed:
 *
 *   - `isConnectionExpensive` is always false. A television is on ethernet or on the
 *     householder's own wifi; there is no metered mobile connection to be expensive.
 *   - `isWifiEnabled` is not reported. getStatus says whether wifi is CONNECTED, not
 *     whether the radio is on, and those are different questions. It is left undefined,
 *     which the type declares as optional, rather than answered with the wrong one.
 *   - cellular, bluetooth, vpn, wimax and `other` never appear. getStatus reports wired,
 *     wifi and wifiDirect; wifiDirect is a peer-to-peer link to a phone, not a route to
 *     the internet, so it is deliberately not treated as a connection.
 *   - the reachability probe. Upstream NetInfo fetches a URL on a timer when the native
 *     side gives no verdict; here connman has already made that judgement and its
 *     `useNativeReachability: true` default says to trust it. Running a second probe would
 *     spend a request every minute to second-guess the set's own answer.
 */
import * as TurboModuleRegistry from 'react-native/Libraries/TurboModule/TurboModuleRegistry';
import RCTDeviceEventEmitter from 'react-native/Libraries/EventEmitter/RCTDeviceEventEmitter';
import * as React from 'react';

// The device event platform/NetInfo.cpp emits, and the module it emits from. `get` rather
// than `getEnforcing`: a bundle run against a runtime that predates this module should
// report 'unknown' - which is the truth, it cannot ask - instead of throwing an Invariant
// Violation while the app's first import is still evaluating.
const STATUS_EVENT = 'webosNetworkStatus';
const Native = TurboModuleRegistry.get('WebOSNetInfo');

// How long fetch() waits for the first status before answering 'unknown'.
//
// Only ever waited once, and only when the subscription is live but has not yet replied -
// the window between the module being constructed and connman's first push, which an app
// that calls fetch() from its very first effect can land in. Answering 'unknown' there
// would be honest but useless: the real answer is a frame away. 2000 ms is
// LunaService::callSync's own default timeout, which is this port's existing figure for
// "the bus should have answered by now".
const FIRST_STATUS_TIMEOUT_MS = 2000;

export const NetInfoStateType = {
    unknown: 'unknown',
    none: 'none',
    cellular: 'cellular',
    wifi: 'wifi',
    bluetooth: 'bluetooth',
    ethernet: 'ethernet',
    wimax: 'wimax',
    vpn: 'vpn',
    other: 'other',
};

export const NetInfoCellularGeneration = {
    '2g': '2g',
    '3g': '3g',
    '4g': '4g',
    '5g': '5g',
};

const UNKNOWN_STATE = {
    type: NetInfoStateType.unknown,
    isConnected: null,
    isInternetReachable: null,
    details: null,
};

// ---------------------------------------------------------------------------------------
// connectionmanager's payload -> NetInfoState

function isUp(iface) {
    return !!iface && iface.state === 'connected';
}

// The interface an app's traffic will actually leave by, which is not simply "whichever is
// connected": a set can be plugged in AND associated with an access point. `onInternet`
// decides it when it can, because an interface that is on the internet is by definition the
// one carrying the route; otherwise wired wins, which is connman's own service ordering.
function chooseInterface(status) {
    const wired = status.wired;
    const wifi = status.wifi;
    if (isUp(wired) && wired.onInternet === 'yes') return ['ethernet', wired];
    if (isUp(wifi) && wifi.onInternet === 'yes') return ['wifi', wifi];
    if (isUp(wired)) return ['ethernet', wired];
    if (isUp(wifi)) return ['wifi', wifi];
    return [null, null];
}

// Two fields say this, at two different scopes, and which one leads depends on what was
// asked. `isInternetConnectionAvailable` is set-wide - LG documents it as "Any internet
// connection is available" and marks it required - so it is the better answer for the state
// as a whole. `onInternet` belongs to one interface and is marked optional, so it is the
// better answer when an app named that interface: a set that is plugged in and also on wifi
// can have a route out over one of them and not the other, and fetch('ethernet') asking
// about the cable must not be handed the wifi's verdict.
function reachability(status, iface, named) {
    const own = iface && iface.onInternet;
    if (named) {
        if (own === 'yes') return true;
        if (own === 'no') return false;
    }
    if (typeof status.isInternetConnectionAvailable === 'boolean') {
        return status.isInternetConnectionAvailable;
    }
    if (own === 'yes') return true;
    if (own === 'no') return false;
    // connman is still deciding, or this firmware does not say. Null is NetInfo's own
    // "not yet known", and it is the truthful answer to a question nobody has answered.
    return null;
}

function detailsFor(type, iface) {
    const common = {
        isConnectionExpensive: false,
        ipAddress: typeof iface.ipAddress === 'string' ? iface.ipAddress : null,
        // NetInfo calls it subnet; connman calls it netmask. Same value.
        subnet: typeof iface.netmask === 'string' ? iface.netmask : null,
    };
    if (type !== 'wifi') return common;
    return {
        ...common,
        ssid: typeof iface.ssid === 'string' ? iface.ssid : null,
        bssid: null,
        strength: null,
        frequency: null,
        linkSpeed: null,
        rxLinkSpeed: null,
        txLinkSpeed: null,
    };
}

// `status` is connectionmanager's reply, or null when there has been none.
// `requestedInterface` is NetInfo.fetch's optional argument - 'wifi' or 'ethernet' - which
// asks about one interface whether or not it is the one carrying traffic.
function toNetInfoState(status, requestedInterface) {
    if (!status || typeof status !== 'object') return UNKNOWN_STATE;

    // A refusal is not a disconnection. An access-control group that declines the call
    // answers {returnValue: false, errorText: ...}, and reporting that as 'none' would tell
    // an app the television is offline when what happened is that it was not allowed to
    // ask.
    if (status.returnValue === false) return UNKNOWN_STATE;

    let type;
    let iface;
    if (requestedInterface === 'wifi') {
        type = 'wifi';
        iface = status.wifi;
    } else if (requestedInterface === 'ethernet' || requestedInterface === 'wired') {
        type = 'ethernet';
        iface = status.wired;
    } else {
        [type, iface] = chooseInterface(status);
    }

    if (!isUp(iface)) {
        // A reply that describes no interfaces at all is a firmware answering a shape this
        // was not written against, and 'unknown' is the honest reading of it - not 'none',
        // which claims a set was asked and said no.
        if (!describesInterfaces(status)) return UNKNOWN_STATE;
        // Asked and answered: nothing is connected. isInternetReachable is false rather
        // than null here because NetInfo's own disconnected state declares it boolean, and
        // a set with no link genuinely cannot reach anything.
        return {
            type: NetInfoStateType.none,
            isConnected: false,
            isInternetReachable: false,
            details: null,
        };
    }

    return {
        type,
        isConnected: true,
        isInternetReachable: reachability(status, iface, !!requestedInterface),
        details: detailsFor(type, iface),
    };
}

function describesInterfaces(status) {
    return (
        (!!status.wired && typeof status.wired === 'object') ||
        (!!status.wifi && typeof status.wifi === 'object')
    );
}

// ---------------------------------------------------------------------------------------
// The singleton NetInfo manages, and the listeners on it

const listeners = new Set();
let latestStatus = null;      // connectionmanager's last payload
let latestState = null;       // the NetInfoState derived from it
// Whether the first-status wait has already been resolved one way or the other, so that a
// set which never answers costs the timeout once rather than on every fetch().
let firstStatusSettled = Native ? !Native.subscribed : true;
const firstStatusWaiters = new Set();

function settleFirstStatus() {
    firstStatusSettled = true;
    const waiting = Array.from(firstStatusWaiters);
    firstStatusWaiters.clear();
    waiting.forEach(resolve => resolve());
}

function acceptStatus(status) {
    latestStatus = status;
    latestState = toNetInfoState(status);
    if (!firstStatusSettled) settleFirstStatus();
    // A copy per listener is not made: NetInfoState is treated as immutable by every
    // consumer of this package, and the object is rebuilt from scratch on each status.
    listeners.forEach(listener => listener(latestState));
}

if (Native) {
    RCTDeviceEventEmitter.addListener(STATUS_EVENT, acceptStatus);
    // Seed from whatever the native side already holds. The subscription is started when
    // the module is constructed, which is usually before this bundle finishes evaluating,
    // so the first status is often already in hand and no app ever sees 'unknown'.
    Promise.resolve(Native.getStatus())
        .then(status => {
            if (status && !latestStatus) acceptStatus(status);
        })
        .catch(() => {
            // getStatus is written not to reject. If a future one does, an unhandled
            // rejection at import time would be a far worse failure than 'unknown'.
        });
}

function waitForFirstStatus() {
    if (firstStatusSettled) return Promise.resolve();
    return new Promise(resolve => {
        // The timer is cancelled by the waiter itself, so a status that arrives in time
        // does not leave a closure armed for the rest of the two seconds.
        const timer = setTimeout(settleFirstStatus, FIRST_STATUS_TIMEOUT_MS);
        firstStatusWaiters.add(() => {
            clearTimeout(timer);
            resolve();
        });
    });
}

// ---------------------------------------------------------------------------------------
// The package's public surface, matching @react-native-community/netinfo 12.0.1

/**
 * Accepted so that an app calling it does not crash, and then ignored - which is the whole
 * truth and worth stating rather than hiding behind a no-op.
 *
 * Every field of NetInfoConfiguration except `shouldFetchWiFiSSID` configures the
 * JavaScript reachability probe, and no probe runs here: connman has already decided, and
 * upstream's own `useNativeReachability: true` default is the instruction to believe it.
 * `shouldFetchWiFiSSID` is moot too - getStatus reports the ssid unconditionally, so there
 * is no permission-gated second call to opt into.
 */
export function configure() {}

export function fetch(requestedInterface) {
    if (latestStatus || firstStatusSettled) {
        // A named interface is always derived afresh: latestState describes the interface
        // carrying traffic, which may not be the one being asked about.
        return Promise.resolve(
            requestedInterface
                ? toNetInfoState(latestStatus, requestedInterface)
                : latestState || UNKNOWN_STATE,
        );
    }
    return waitForFirstStatus().then(() =>
        requestedInterface
            ? toNetInfoState(latestStatus, requestedInterface)
            : latestState || UNKNOWN_STATE,
    );
}

/**
 * Upstream re-reads the native state and re-runs its reachability probe. Here the
 * subscription means the state is never stale - connman pushes on every change, and there
 * is nothing a second query could learn that the last push did not already say - so this is
 * fetch(). It is kept because apps call it, and because the contract it promises, "the
 * value you get back is current", is one this genuinely keeps.
 */
export function refresh() {
    return fetch();
}

export function addEventListener(listener) {
    listeners.add(listener);

    // Upstream calls a new listener with the latest state soon after it subscribes, and
    // apps rely on that as their initial read. Deliberately asynchronous even when the
    // state is already known: a listener invoked synchronously from inside addEventListener
    // runs before the effect that registered it has returned its cleanup, which is a
    // setState-during-render away from a React warning.
    if (latestState) {
        Promise.resolve().then(() => {
            if (listeners.has(listener)) listener(latestState);
        });
    } else {
        fetch().then(state => {
            if (listeners.has(listener)) listener(state);
        });
    }

    return () => {
        listeners.delete(listener);
    };
}

export function useNetInfo() {
    const [state, setState] = React.useState(UNKNOWN_STATE);
    React.useEffect(() => addEventListener(setState), []);
    return state;
}

/**
 * Upstream gives this hook its own isolated State object with its own configuration and its
 * own reachability probe. Neither exists here - there is one subscription to one connection
 * manager, and configuration has nothing to configure - so this is the singleton with a
 * refresh function beside it. `isPaused` stops the hook updating, which is the one part of
 * the isolated instance that means something without a probe to pause.
 */
export function useNetInfoInstance(isPaused = false) {
    const [state, setState] = React.useState(UNKNOWN_STATE);
    React.useEffect(() => {
        if (isPaused) return undefined;
        return addEventListener(setState);
    }, [isPaused]);
    return {netInfo: state, refresh};
}

export default {
    configure,
    fetch,
    refresh,
    addEventListener,
    useNetInfo,
    useNetInfoInstance,
};
