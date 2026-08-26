// A television app, written the way any React Native app is written - except for the one
// thing that only exists here.
//
// LunaService is webOS' service bus: every TV API is a luna call. This is what makes the
// port a webOS platform rather than a renderer that happens to run on a television.
// See platform/LunaService.h.
// The platform's own setup has to run before React Native's components are evaluated.
import '../js/setup';

import React, {useState} from 'react';
import {AppRegistry, NativeModules, Pressable, Text, View} from 'react-native';

const CALLS = [
    {
        label: 'System info',
        uri: 'luna://com.webos.service.tv.systemproperty/getSystemInfo',
        payload: {keys: ['modelName', 'firmwareVersion', 'sdkVersion', 'UHD']},
    },
    {
        label: 'Foreground app',
        uri: 'luna://com.webos.applicationManager/getForegroundAppInfo',
        payload: {},
    },
    {
        label: 'Connection status',
        uri: 'luna://com.webos.service.connectionmanager/getStatus',
        payload: {},
    },
];

function Button({label, onPress}) {
    const [focused, setFocused] = useState(false);
    return (
        <Pressable
            onFocus={() => setFocused(true)}
            onBlur={() => setFocused(false)}
            onPress={onPress}
            style={{
                width: 340, height: 78, marginRight: 22, paddingLeft: 24, paddingTop: 20,
                borderRadius: 12, borderWidth: 2,
                borderColor: focused ? '#41cd52' : '#30363d',
                backgroundColor: focused ? '#152b1a' : '#161b22',
            }}>
            <Text style={{fontSize: 26, color: focused ? '#41cd52' : '#c9d1d9'}}>{label}</Text>
        </Pressable>
    );
}

function App() {
    const [reply, setReply] = useState('press OK on one of these');

    async function run(entry) {
        setReply('calling ' + entry.uri);
        try {
            const result = await NativeModules.LunaService.call(entry.uri, entry.payload);
            setReply(JSON.stringify(result, null, 1).slice(0, 600));
        } catch (error) {
            setReply('failed: ' + String(error));
        }
    }

    return (
        <View style={{flex: 1, backgroundColor: '#0d1117', paddingLeft: 90, paddingTop: 60}}>
            <Text style={{fontSize: 42, color: '#ffffff', marginBottom: 8}}>luna-service</Text>
            <Text style={{fontSize: 22, color: '#8b949e', marginBottom: 30}}>
                webOS APIs, called from JavaScript
            </Text>

            <View style={{flexDirection: 'row', marginBottom: 34}}>
                {CALLS.map(entry => (
                    <Button key={entry.label} label={entry.label} onPress={() => run(entry)} />
                ))}
            </View>

            <Text style={{fontSize: 20, color: '#c9d1d9', width: 1500}}>{reply}</Text>
        </View>
    );
}

AppRegistry.registerComponent('WebOSExample', () => App);
