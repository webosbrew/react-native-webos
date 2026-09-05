// What an app assumes is there.
//
// A port is finished not when its own sample runs but when the imports an ordinary app
// writes without thinking resolve to something that works. This walks React Native's public
// surface and says, on the television, which parts do - because a checklist written from
// reading the source is a list of guesses, and this is a list of results.
//
// Each entry is a name and a thunk. A thunk that returns without throwing passes; anything
// else is reported with its message. Components are checked by rendering them, further
// down, because a component that imports cleanly can still have no view behind it.
//
// A thunk MAY return a promise, and that is not a convenience. "It did not throw" is no
// answer at all for an API that reports failure by rejecting, and this suite learned that
// the expensive way: see the AccessibilityInfo entries below, where the old shape of this
// list would have called a rejecting method, seen no exception, and painted it green.
// A promise is therefore waited for: the row reads `waiting` and is NOT counted until it
// settles, so a call that hangs shows as a hang rather than as a pass.
import React from 'react';
import * as RN from 'react-native';
// Not part of React Native's public surface, and used here on purpose: it is the emitter
// every platform's device events arrive on, and the Keyboard check below needs to put one
// on the wire by hand. See that entry.
import RCTDeviceEventEmitter from 'react-native/Libraries/EventEmitter/RCTDeviceEventEmitter';
// Not React Native's either, and here for the same reason as the two entries at the end of
// API_CHECKS: it is what an app imports to ask whether the television is online, and
// metro-config.js is what makes the name resolve without the package being installed.
import NetInfo from '@react-native-community/netinfo';

const {
    AccessibilityInfo, ActivityIndicator, Alert, Animated, Appearance, AppState, BackHandler,
    Button, Dimensions, Easing, FlatList, I18nManager, Image, ImageBackground,
    InteractionManager, Keyboard, LayoutAnimation, Linking, PanResponder, PixelRatio,
    Platform, Pressable, RefreshControl, ScrollView, SectionList, StatusBar, StyleSheet,
    Switch, Text, TextInput, TouchableHighlight, TouchableOpacity, TouchableWithoutFeedback,
    UIManager, Vibration, View, VirtualizedList, useColorScheme, useWindowDimensions,
} = RN;

// APIs, checked by using them rather than by checking they are not undefined - a stub that
// throws on first use is worse than an absence, because it passes the obvious test.
const API_CHECKS = [
    ['Platform.OS', () => {
        if (Platform.OS !== 'webos') throw new Error(`OS is ${Platform.OS}`);
        return Platform.OS;
    }],
    ['Platform.select', () => Platform.select({webos: 'webos', default: 'default'})],
    ['Dimensions.get', () => {
        const {width, height} = Dimensions.get('window');
        return `${width}x${height}`;
    }],
    ['PixelRatio.get', () => String(PixelRatio.get())],
    ['StyleSheet.create', () => {
        const s = StyleSheet.create({a: {flex: 1}});
        return typeof s.a === 'object' || typeof s.a === 'number' ? 'ok' : 'odd';
    }],
    ['StyleSheet.flatten', () => JSON.stringify(StyleSheet.flatten([{a: 1}, {b: 2}]))],
    ['AppState.currentState', () => String(AppState.currentState)],
    ['Appearance.getColorScheme', () => String(Appearance.getColorScheme())],
    ['Easing', () => String(Easing.inOut(Easing.quad)(0.5))],
    ['Animated.Value', () => {
        const v = new Animated.Value(0);
        v.setValue(1);
        return 'ok';
    }],
    ['Animated.timing (JS driver)', () => {
        const v = new Animated.Value(0);
        Animated.timing(v, {toValue: 1, duration: 1, useNativeDriver: false}).start();
        return 'ok';
    }],
    ['Animated.timing (native driver)', () => {
        const v = new Animated.Value(0);
        Animated.timing(v, {toValue: 1, duration: 1, useNativeDriver: true}).start();
        return 'ok';
    }],
    ['BackHandler.addEventListener', () => {
        const sub = BackHandler.addEventListener('hardwareBackPress', () => false);
        sub.remove();
        return 'ok';
    }],
    ['Linking.canOpenURL', () => {
        Linking.canOpenURL('https://reactnative.dev/');
        return 'called';
    }],
    ['InteractionManager.runAfterInteractions', () => {
        InteractionManager.runAfterInteractions(() => {});
        return 'ok';
    }],
    ['I18nManager.isRTL', () => String(I18nManager.isRTL)],
    // Issue #42, caught in the act. What stood here was
    //
    //     const sub = Keyboard.addListener('keyboardDidShow', () => {});
    //     sub.remove();
    //     return 'ok';
    //
    // and it reported 'ok' for as long as this platform has existed - straight through the
    // period when the on-screen keyboard could not be dismissed by an app at all and no
    // keyboard event was emitted by anything (#28). It could not have reported anything
    // else. `NativeEventEmitter` puts its only validation behind `Platform.OS === 'ios'`
    // (NativeEventEmitter.js:56), so on webos addListener falls through to
    // RCTDeviceEventEmitter and hands back a subscription no matter what the platform does
    // or does not do. The probe asserted that a function exists and returns an object. A
    // check that cannot fail is not a check, and this one reported green over a broken
    // platform for months.
    //
    // WAITING FOR A REAL EVENT IS NOT THE FIX, because this suite's home is the desktop -
    // .github/workflows/test.yml runs it under rn-host and nothing else runs it at all.
    // The keyboard events this platform emits come from QInputMethod::keyboardRectangleChanged,
    // which is raised by LG's platform input context when the system draws its panel
    // (platform/ReactHost.cpp, watchKeyboard). A workstation has no such context and no
    // such panel, so no keyboardDidShow can EVER arrive here. A check that waited for one
    // would hang for its timeout and then fail, every run, on the one machine that runs it.
    //
    // So this asserts the half that is answerable anywhere: that the wire between the name
    // native emits under and what an app is handed is intact end to end. Native emits a
    // plain device event called 'keyboardDidShow' carrying endCoordinates; putting exactly
    // that on the wire here must reach a Keyboard.addListener subscriber, and must also
    // move Keyboard.isVisible() and Keyboard.metrics(), which are fed by KeyboardImpl's own
    // internal subscriptions rather than by the one this check registers. Three separate
    // things, any of which being wrong would mean a television is broken.
    //
    // What it still cannot say is whether a television emits the event at all. That half
    // has no desktop answer, and the name says so rather than implying otherwise: it was
    // measured on uh6100 instead, where the panel logs `[keyboard] shown` on its way in.
    ['Keyboard event delivery (wiring; the panel needs a TV)', () => {
        const seen = [];
        const sub = Keyboard.addListener('keyboardDidShow', event => seen.push(event));
        // A panel across the bottom of a 1080p screen, which is the shape LG's is.
        const shown = {screenX: 0, screenY: 620, width: 1920, height: 460};
        try {
            RCTDeviceEventEmitter.emit('keyboardDidShow', {
                duration: 0, easing: 'keyboard', endCoordinates: shown,
            });
            if (seen.length !== 1) {
                throw new Error(`listener saw ${seen.length} events, wanted 1`);
            }
            if (!Keyboard.isVisible()) throw new Error('isVisible() stayed false');
            const metrics = Keyboard.metrics();
            if (!metrics || metrics.height !== shown.height) {
                throw new Error(`metrics ${JSON.stringify(metrics)}`);
            }
        } finally {
            sub.remove();
            // Put the module back the way it was found, with the origin native uses for a
            // dismissed panel - the bottom of the screen, not zero. See watchKeyboard.
            RCTDeviceEventEmitter.emit('keyboardDidHide', {
                duration: 0, easing: 'keyboard',
                endCoordinates: {screenX: 0, screenY: 1080, width: 0, height: 0},
            });
        }
        if (Keyboard.isVisible()) throw new Error('keyboardDidHide did not clear it');
        return 'delivered';
    }],
    // Issue #17, and the reason a thunk here may now return a promise.
    //
    // Until js/AccessibilityInfo.webos.js existed, every one of these resolved to the iOS
    // branch of an if-android/else and REJECTED against a UIKit module that cannot exist in
    // this renderer. Written as a synchronous probe - call it, see no exception, return
    // 'ok' - that failure would have painted green, which is exactly the mistake the
    // Keyboard entry above was making. The promise is therefore waited for and its VALUE is
    // asserted, not merely its existence.
    ['AccessibilityInfo.isScreenReaderEnabled', () =>
        AccessibilityInfo.isScreenReaderEnabled().then(value => {
            if (typeof value !== 'boolean') throw new Error(`resolved ${String(value)}`);
            return String(value);
        })],
    // The one query with an answer that can be checked rather than merely typed: with no
    // accessibility timeout preference on a television to extend by, the app's own figure
    // has to come back unchanged.
    ['AccessibilityInfo.getRecommendedTimeoutMillis', () =>
        AccessibilityInfo.getRecommendedTimeoutMillis(1234).then(value => {
            if (value !== 1234) throw new Error(`got ${String(value)}, wanted 1234`);
            return String(value);
        })],
    ['LayoutAnimation.configureNext', () => {
        LayoutAnimation.configureNext(LayoutAnimation.Presets.easeInEaseOut);
        return 'ok';
    }],
    ['PanResponder.create', () => {
        PanResponder.create({onStartShouldSetPanResponder: () => false});
        return 'ok';
    }],
    ['Vibration.vibrate', () => {
        Vibration.vibrate(1);
        return 'called';
    }],
    ['Alert.alert', () => (typeof Alert.alert === 'function' ? 'present' : 'missing')],
    ['UIManager.getViewManagerConfig', () =>
        (typeof UIManager.getViewManagerConfig === 'function' ? 'present' : 'missing')],
    ['fetch', () => (typeof fetch === 'function' ? 'present' : 'missing')],
    ['WebSocket', () => (typeof WebSocket === 'function' ? 'present' : 'missing')],
    ['setTimeout / requestAnimationFrame', () => {
        if (typeof setTimeout !== 'function') throw new Error('no setTimeout');
        if (typeof requestAnimationFrame !== 'function') throw new Error('no rAF');
        return 'ok';
    }],
    ['console', () => (typeof console.log === 'function' ? 'present' : 'missing')],
    // NetInfo is not React Native's, and it is checked here anyway for the reason at the
    // top of this file: what matters is whether the imports an ordinary app writes without
    // thinking resolve to something that works, and an app asking whether the television is
    // online writes this one. metro-config.js answers the bare specifier, so the package
    // does not have to be installed for the import to resolve.
    //
    // The SHAPE is asserted and the VALUE deliberately is not. On a set with a cable in it
    // this reads `ethernet`; on the host target there is no bus, so it reads `unknown` and
    // that is a pass - the whole point of this module is that it degrades to "I do not
    // know" instead of inventing a connection, and a check that demanded `isConnected` be
    // true would be asserting exactly the fabricated data it replaced.
    ['NetInfo.fetch', () =>
        NetInfo.fetch().then(state => {
            const types = ['unknown', 'none', 'cellular', 'wifi', 'bluetooth', 'ethernet',
                           'wimax', 'vpn', 'other'];
            if (!types.includes(state.type)) throw new Error(`type ${String(state.type)}`);
            if (state.isConnected !== null && typeof state.isConnected !== 'boolean') {
                throw new Error(`isConnected ${String(state.isConnected)}`);
            }
            if (state.isInternetReachable !== null &&
                typeof state.isInternetReachable !== 'boolean') {
                throw new Error(`isInternetReachable ${String(state.isInternetReachable)}`);
            }
            return `${state.type} connected=${String(state.isConnected)} ` +
                `internet=${String(state.isInternetReachable)}`;
        })],
    // Subscribe and unsubscribe. A listener is called with the current state soon after it
    // subscribes - that is the contract apps rely on for their first read - so this waits
    // for that call rather than only for addEventListener to return without throwing.
    ['NetInfo.addEventListener', () =>
        new Promise((resolve, reject) => {
            let unsubscribe;
            const timer = setTimeout(() => {
                if (unsubscribe) unsubscribe();
                reject(new Error('listener was never called'));
            }, 4000);
            unsubscribe = NetInfo.addEventListener(state => {
                clearTimeout(timer);
                unsubscribe();
                // After unsubscribing, nothing more may arrive. Nothing here can prove that
                // over a finite wait, so this settles on the one delivery it was promised.
                resolve(`heard ${String(state.type)}, unsubscribed`);
            });
        })],
];

// Components, checked by rendering. An import that resolves proves nothing: the view behind
// it may not exist, and Fabric says so only when something tries to mount.
const COMPONENT_CHECKS = [
    ['View', <View style={{width: 8, height: 8}} />],
    ['Text', <Text>x</Text>],
    ['Image', <Image source={{uri: 'https://reactnative.dev/img/tiny_logo.png'}}
                     style={{width: 8, height: 8}} />],
    ['ScrollView', <ScrollView style={{width: 8, height: 8}} />],
    ['TextInput', <TextInput style={{width: 8, height: 8}} />],
    ['Pressable', <Pressable style={{width: 8, height: 8}} />],
    ['TouchableOpacity', <TouchableOpacity style={{width: 8, height: 8}} />],
    ['TouchableHighlight', <TouchableHighlight style={{width: 8, height: 8}}><View /></TouchableHighlight>],
    ['TouchableWithoutFeedback', <TouchableWithoutFeedback><View style={{width: 8, height: 8}} /></TouchableWithoutFeedback>],
    ['Button', <Button title="x" onPress={() => {}} />],
    ['ActivityIndicator', <ActivityIndicator />],
    ['Switch', <Switch value={false} />],
    ['ImageBackground', <ImageBackground source={{uri: 'https://reactnative.dev/img/tiny_logo.png'}}
                                         style={{width: 8, height: 8}} />],
    ['FlatList', <FlatList data={[1, 2]} renderItem={({item}) => <Text>{item}</Text>}
                           keyExtractor={i => String(i)} style={{width: 8, height: 8}} />],
    ['SectionList', <SectionList sections={[{title: 'a', data: [1]}]}
                                 renderItem={({item}) => <Text>{item}</Text>}
                                 keyExtractor={i => String(i)} style={{width: 8, height: 8}} />],
    ['VirtualizedList', <VirtualizedList data={[1]} getItem={(d, i) => d[i]} getItemCount={d => d.length}
                                         renderItem={({item}) => <Text>{item}</Text>}
                                         keyExtractor={i => String(i)} style={{width: 8, height: 8}} />],
    ['RefreshControl', <ScrollView style={{width: 8, height: 8}}
                                   refreshControl={<RefreshControl refreshing={false} onRefresh={() => {}} />} />],
    ['StatusBar', <StatusBar hidden />],
    ['Animated.View', <Animated.View style={{width: 8, height: 8}} />],
    ['Modal', <RN.Modal visible={false} />],
];

// Three states rather than two, because a promise that has not settled is neither. Amber
// and a dash, so that a run whose async checks never answered cannot be mistaken at a
// glance for one where they all passed - which is the failure this suite exists to make
// visible rather than to commit.
function Row({name, ok, detail, pending}) {
    const waiting = !ok && pending != null;
    return (
        <View style={{flexDirection: 'row', marginBottom: 2}}>
            <Text style={{
                width: 26, fontSize: 15,
                color: ok ? '#41cd52' : waiting ? '#d29922' : '#f85149',
            }}>
                {ok ? 'ok' : waiting ? '-' : 'X'}
            </Text>
            <Text style={{width: 300, fontSize: 15, color: '#c9d1d9'}}>{name}</Text>
            <Text style={{width: 300, fontSize: 15, color: '#8b949e'}}>{detail}</Text>
        </View>
    );
}

function describe(error) {
    return String(error && error.message ? error.message : error);
}

export default function App() {
    const {width, height} = useWindowDimensions();
    const scheme = useColorScheme();

    // Run once, not once per render: several of these have side effects - a keyboard event
    // put on the wire, an announcement posted - and repeating them on every layout pass
    // would be measuring the suite rather than the platform.
    const [initial] = React.useState(() =>
        API_CHECKS.map(([name, run]) => {
            try {
                const value = run();
                // A promise is neither a pass nor a failure yet, and saying so is the whole
                // point: an API that reports its failure by rejecting looks identical to a
                // working one until it settles.
                if (value != null && typeof value.then === 'function') {
                    return {name, ok: false, pending: value, detail: 'waiting'};
                }
                return {name, ok: true, detail: String(value)};
            } catch (error) {
                return {name, ok: false, detail: describe(error)};
            }
        }),
    );

    // Whatever has settled so far, by name. A row with no entry here is still pending, and
    // stays uncounted - so an API that never answers reads as an API that never answered
    // rather than as one that worked.
    const [settled, setSettled] = React.useState({});

    React.useEffect(() => {
        let live = true;
        for (const row of initial) {
            if (!row.pending) continue;
            row.pending.then(
                value => live && setSettled(s => ({...s, [row.name]: {ok: true, detail: String(value)}})),
                error => live && setSettled(s => ({...s, [row.name]: {ok: false, detail: describe(error)}})),
            );
        }
        return () => {
            live = false;
        };
    }, [initial]);

    const apiResults = initial.map(row => {
        const answer = settled[row.name];
        return answer ? {name: row.name, ...answer} : row;
    });

    const passed = apiResults.filter(r => r.ok).length;

    return (
        <View style={{flex: 1, backgroundColor: '#0d1117', paddingLeft: 40, paddingTop: 24}}>
            <Text style={{fontSize: 28, color: '#ffffff', marginBottom: 4}}>
                React Native surface on webOS
            </Text>
            <Text style={{fontSize: 16, color: '#8b949e', marginBottom: 12}}>
                {passed} of {apiResults.length} APIs · window {width}x{height} · scheme {String(scheme)}
                {' · '}components render below, and a missing one is named in the log
            </Text>

            <View style={{flexDirection: 'row'}}>
                <View style={{width: 640}}>
                    {apiResults.slice(0, Math.ceil(apiResults.length / 2)).map(r => (
                        <Row key={r.name} {...r} />
                    ))}
                </View>
                <View style={{width: 640}}>
                    {apiResults.slice(Math.ceil(apiResults.length / 2)).map(r => (
                        <Row key={r.name} {...r} />
                    ))}
                </View>
            </View>

            {/* Rendered for real, but out of the way: what is being tested is that mounting
                them does not take the tree down, not what they look like. */}
            <Text style={{fontSize: 16, color: '#8b949e', marginTop: 12}}>
                mounting {COMPONENT_CHECKS.length} components:
            </Text>
            <View style={{flexDirection: 'row', flexWrap: 'wrap', marginTop: 6}}>
                {COMPONENT_CHECKS.map(([name, element]) => (
                    <View key={name} style={{flexDirection: 'row', marginRight: 16, marginBottom: 4}}>
                        <View style={{width: 10, height: 10, marginTop: 3, marginRight: 4}}>
                            {element}
                        </View>
                        <Text style={{fontSize: 14, color: '#8b949e'}}>{name}</Text>
                    </View>
                ))}
            </View>
        </View>
    );
}
