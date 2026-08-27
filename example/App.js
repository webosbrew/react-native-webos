// The app itself, in its own module so that Fast Refresh can replace it in place.
// A module that calls AppRegistry.registerComponent is not a refresh boundary - React
// has no component to re-render there - and metro reloads the whole app instead. Keeping
// the entry point to one line is what makes an edit here arrive without a restart.
import React, {useEffect, useRef, useState} from 'react';
import {Alert, Animated, AppState, BackHandler, Easing, Linking, Pressable, Text, View} from 'react-native';

// Focus and press are different things and both have to be visible. Focus says where the
// remote is pointing; press says the control is being held right now - which is the only
// way to see, by eye, that a touch arrived and has not yet ended. Without the second, a
// pointer that delivers touchStart and one that delivers nothing look identical.
function Button({label, onPress}) {
    const [focused, setFocused] = useState(false);
    return (
        <Pressable
            onFocus={() => setFocused(true)}
            onBlur={() => setFocused(false)}
            onPress={onPress}
            style={({pressed}) => ({
                width: 460, height: 78, marginBottom: 20, paddingLeft: 26, paddingTop: 20,
                borderRadius: 12, borderWidth: 2,
                borderColor: pressed ? '#f0f6fc' : focused ? '#41cd52' : '#30363d',
                backgroundColor: pressed ? '#2ea043' : focused ? '#152b1a' : '#161b22',
            })}>
            {({pressed}) => (
                <Text style={{fontSize: 26,
                              color: pressed ? '#ffffff' : focused ? '#41cd52' : '#c9d1d9'}}>
                    {pressed ? `${label}  (held)` : label}
                </Text>
            )}
        </Pressable>
    );
}

// Animated, driven from JavaScript: a value is interpolated on every frame and written
// back as a prop, which is the path that works anywhere React Native renders at all. The
// native driver is the other one, and it needs the C++ animated backend turned on.
function Marker({native}) {
    const progress = useRef(new Animated.Value(0)).current;

    useEffect(() => {
        const loop = Animated.loop(
            Animated.sequence([
                Animated.timing(progress, {
                    toValue: 1, duration: 1200, easing: Easing.inOut(Easing.quad),
                    useNativeDriver: native,
                }),
                Animated.timing(progress, {
                    toValue: 0, duration: 1200, easing: Easing.inOut(Easing.quad),
                    useNativeDriver: native,
                }),
            ]),
        );
        loop.start();
        return () => loop.stop();
    }, [progress, native]);

    return (
        <Animated.View
            style={{
                width: 64, height: 64, borderRadius: 32,
                backgroundColor: native ? '#58a6ff' : '#41cd52',
                opacity: progress.interpolate({inputRange: [0, 1], outputRange: [0.35, 1]}),
                transform: [
                    {translateX: progress.interpolate({inputRange: [0, 1], outputRange: [0, 420]})},
                ],
            }}
        />
    );
}

function App() {
    const [state, setState] = useState(AppState.currentState);
    // A stand-in for a navigation stack, which is the only thing BackHandler is ever really
    // used for: Back pops a screen while there is one, and the app leaves when there is not.
    const [depth, setDepth] = useState(0);
    const depthRef = useRef(0);
    const [history, setHistory] = useState([]);
    const [linkResult, setLinkResult] = useState('not asked');

    useEffect(() => {
        // Returning true means handled, and BackHandler stops there. Returning false - or
        // having no subscription left - is what reaches exitApp and closes the app.
        //
        // The answer has to be known now, which is why the depth is read from a ref rather
        // than from state: a functional setState updater does not run before this returns,
        // so deciding inside one answers false every time and the app closes on the first
        // Back press. react-navigation keeps its stack outside React state for the same
        // reason.
        const back = BackHandler.addEventListener('hardwareBackPress', () => {
            if (depthRef.current === 0) {
                return false;
            }
            depthRef.current -= 1;
            setDepth(depthRef.current);
            return true;
        });
        return () => back.remove();
    }, []);

    useEffect(() => {
        const subscription = AppState.addEventListener('change', next => {
            setState(next);
            setHistory(previous => [...previous.slice(-5), next]);
        });
        return () => subscription.remove();
    }, []);

    async function open() {
        const url = 'https://reactnative.dev/';
        try {
            const supported = await Linking.canOpenURL(url);
            setLinkResult('canOpenURL: ' + supported);
            if (supported) {
                await Linking.openURL(url);
                setLinkResult('opened ' + url);
            }
        } catch (error) {
            setLinkResult('failed: ' + String(error));
        }
    }

    return (
        <View style={{flex: 1, backgroundColor: '#0d1117', paddingLeft: 90, paddingTop: 60}}>
            <Text style={{fontSize: 42, color: '#ffffff', marginBottom: 10}}>
                Fast Refresh on a TV
            </Text>
            <Text style={{fontSize: 26, color: '#41cd52', marginBottom: 6}}>
                state: {String(state)}
            </Text>
            <Text style={{fontSize: 20, color: '#8b949e', marginBottom: 28}}>
                changes: {history.join(' -> ') || '(none yet)'}
            </Text>

            <Text style={{fontSize: 26, color: '#c9d1d9', marginBottom: 20}}>
                stack depth: {depth} {depth === 0 ? '(Back leaves the app)' : '(Back pops)'}
            </Text>
            <Text style={{fontSize: 20, color: '#8b949e', marginBottom: 8}}>
                Animated: green is the JavaScript driver, blue is the native one
            </Text>
            <Marker native={false} />
            <Marker native={true} />

            <Button
                label="Push a screen"
                onPress={() => {
                    depthRef.current += 1;
                    setDepth(depthRef.current);
                }}
            />
            <Button
                label="Ask something"
                onPress={() =>
                    Alert.alert('Delete this recording?',
                                'It will not be possible to watch it again.', [
                                    {text: 'Cancel'},
                                    {text: 'Delete', style: 'destructive',
                                     onPress: () => setLinkResult('deleted')},
                                ])
                }
            />
            <Button label="Open reactnative.dev in the browser" onPress={open} />
            <Text style={{fontSize: 22, color: '#8b949e'}}>{linkResult}</Text>
        </View>
    );
}

export default App;
