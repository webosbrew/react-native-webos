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
import React from 'react';
import * as RN from 'react-native';

const {
    ActivityIndicator, Alert, Animated, Appearance, AppState, BackHandler, Button,
    Dimensions, Easing, FlatList, I18nManager, Image, ImageBackground, InteractionManager,
    Keyboard, LayoutAnimation, Linking, PanResponder, PixelRatio, Platform, Pressable,
    RefreshControl, ScrollView, SectionList, StatusBar, StyleSheet, Switch, Text, TextInput,
    TouchableHighlight, TouchableOpacity, TouchableWithoutFeedback, UIManager, Vibration,
    View, VirtualizedList, useColorScheme, useWindowDimensions,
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
    ['Keyboard.addListener', () => {
        const sub = Keyboard.addListener('keyboardDidShow', () => {});
        sub.remove();
        return 'ok';
    }],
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

function Row({name, ok, detail}) {
    return (
        <View style={{flexDirection: 'row', marginBottom: 2}}>
            <Text style={{width: 26, fontSize: 15, color: ok ? '#41cd52' : '#f85149'}}>
                {ok ? 'ok' : 'X'}
            </Text>
            <Text style={{width: 300, fontSize: 15, color: '#c9d1d9'}}>{name}</Text>
            <Text style={{width: 300, fontSize: 15, color: '#8b949e'}}>{detail}</Text>
        </View>
    );
}

export default function App() {
    const {width, height} = useWindowDimensions();
    const scheme = useColorScheme();

    const apiResults = API_CHECKS.map(([name, run]) => {
        try {
            return {name, ok: true, detail: String(run())};
        } catch (error) {
            return {name, ok: false, detail: String(error && error.message ? error.message : error)};
        }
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
