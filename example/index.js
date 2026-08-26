// A television app, written the way any React Native app is written.
//
// Two rails, the shape every TV interface has. What is worth watching here is focus
// memory: leave a rail at its fifth tile, go to the other rail, come back, and the fifth
// tile is still where focus lands. See platform/FocusManager.h.
// The platform's own setup has to run before React Native's components are evaluated.
import '../js/setup';

import React, {useState} from 'react';
import {AppRegistry, Pressable, ScrollView, Text, View} from 'react-native';

function Tile({label}) {
    const [focused, setFocused] = useState(false);
    return (
        <Pressable
            onFocus={() => setFocused(true)}
            onBlur={() => setFocused(false)}
            style={{
                width: 260, height: 150, marginRight: 24, padding: 20,
                borderRadius: 16, borderWidth: 2,
                borderColor: focused ? '#41cd52' : '#30363d',
                backgroundColor: focused ? '#152b1a' : '#161b22',
            }}>
            <Text style={{fontSize: 26, color: focused ? '#41cd52' : '#c9d1d9'}}>{label}</Text>
        </Pressable>
    );
}

function Rail({title, prefix}) {
    return (
        <View style={{marginBottom: 40}}>
            <Text style={{fontSize: 28, color: '#8b949e', marginBottom: 14}}>{title}</Text>
            <ScrollView horizontal style={{width: 1700, height: 170}}>
                {Array.from({length: 12}, (unused, index) => (
                    <Tile key={index} label={`${prefix} ${index + 1}`} />
                ))}
            </ScrollView>
        </View>
    );
}

function App() {
    return (
        <View style={{flex: 1, backgroundColor: '#0d1117', paddingLeft: 90, paddingTop: 60}}>
            <Text style={{fontSize: 42, color: '#ffffff', marginBottom: 30}}>
                Rails, with focus memory
            </Text>
            <Rail title="Continue watching" prefix="Show" />
            <Rail title="Recommended" prefix="Film" />
        </View>
    );
}

AppRegistry.registerComponent('WebOSExample', () => App);
