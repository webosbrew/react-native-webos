// A television app, written the way any React Native app is written.
//
// This one is about the network: fetch over Qt's own stack, reported back through
// RCTDeviceEventEmitter the way React Native expects. See platform/Networking.cpp.
// The platform's own setup has to run before React Native's components are evaluated.
import '../js/setup';

import React, {useState} from 'react';
import {AppRegistry, Pressable, Text, View} from 'react-native';

function Button({label, onPress}) {
    const [focused, setFocused] = useState(false);
    return (
        <Pressable
            onFocus={() => setFocused(true)}
            onBlur={() => setFocused(false)}
            onPress={onPress}
            style={{
                width: 420, height: 84, marginBottom: 20, paddingLeft: 28, paddingTop: 22,
                borderRadius: 12, borderWidth: 2,
                borderColor: focused ? '#41cd52' : '#30363d',
                backgroundColor: focused ? '#152b1a' : '#161b22',
            }}>
            <Text style={{fontSize: 28, color: focused ? '#41cd52' : '#c9d1d9'}}>{label}</Text>
        </Pressable>
    );
}

function App() {
    const [status, setStatus] = useState('press OK to fetch');
    const [body, setBody] = useState('');

    async function load(url) {
        setStatus('fetching ' + url);
        setBody('');
        try {
            const response = await fetch(url);
            const text = await response.text();
            setStatus('HTTP ' + response.status + ' · ' + text.length + ' bytes');
            setBody(text.slice(0, 300));
        } catch (error) {
            setStatus('failed: ' + String(error && error.message));
        }
    }

    return (
        <View style={{flex: 1, backgroundColor: '#0d1117', paddingLeft: 90, paddingTop: 70}}>
            <Text style={{fontSize: 44, color: '#ffffff', marginBottom: 8}}>fetch on webOS</Text>
            <Text style={{fontSize: 24, color: '#8b949e', marginBottom: 36}}>{status}</Text>

            <Button label="GET example.com" onPress={() => load('http://example.com/')} />
            <Button label="GET https://reactnative.dev" onPress={() => load('https://reactnative.dev/')} />

            <Text style={{fontSize: 18, color: '#6e7681', marginTop: 20, width: 1500}}>
                {body}
            </Text>
        </View>
    );
}

AppRegistry.registerComponent('WebOSExample', () => App);
