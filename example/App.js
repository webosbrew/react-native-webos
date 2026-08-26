// The app itself, in its own module so that Fast Refresh can replace it in place.
// A module that calls AppRegistry.registerComponent is not a refresh boundary - React
// has no component to re-render there - and metro reloads the whole app instead. Keeping
// the entry point to one line is what makes an edit here arrive without a restart.
import React, {useEffect, useState} from 'react';
import {AppState, Linking, Pressable, Text, View} from 'react-native';

function Button({label, onPress}) {
    const [focused, setFocused] = useState(false);
    return (
        <Pressable
            onFocus={() => setFocused(true)}
            onBlur={() => setFocused(false)}
            onPress={onPress}
            style={{
                width: 460, height: 78, marginBottom: 20, paddingLeft: 26, paddingTop: 20,
                borderRadius: 12, borderWidth: 2,
                borderColor: focused ? '#41cd52' : '#30363d',
                backgroundColor: focused ? '#152b1a' : '#161b22',
            }}>
            <Text style={{fontSize: 26, color: focused ? '#41cd52' : '#c9d1d9'}}>{label}</Text>
        </Pressable>
    );
}

function App() {
    const [state, setState] = useState(AppState.currentState);
    const [history, setHistory] = useState([]);
    const [linkResult, setLinkResult] = useState('not asked');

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

            <Button label="Open reactnative.dev in the browser" onPress={open} />
            <Text style={{fontSize: 22, color: '#8b949e'}}>{linkResult}</Text>
        </View>
    );
}

export default App;
