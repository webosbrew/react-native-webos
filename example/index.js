// A television app, written the way any React Native app is written.
//
// There is nothing webOS-specific below: <Pressable> sets `accessible`, which is what the
// platform reads to decide the remote can land on a view, and onFocus/onBlur/onPress are
// React Native's own. The arrow keys move the highlight geometrically - see
// platform/FocusManager.h - and OK becomes a press, so the same JSX would work on a phone
// under a finger.
// The platform's own setup has to run before React Native's components are evaluated.
import '../js/setup';

import React, {useState} from 'react';
import {AppRegistry, Pressable, Text, View} from 'react-native';

const ITEMS = ['Live TV', 'Apps', 'Inputs', 'Settings'];

function Row({label, onChosen}) {
    const [focused, setFocused] = useState(false);
    return (
        <Pressable
            onFocus={() => setFocused(true)}
            onBlur={() => setFocused(false)}
            onPress={() => onChosen(label)}
            style={{
                width: 620,
                height: 96,
                marginBottom: 20,
                paddingLeft: 32,
                paddingTop: 26,
                backgroundColor: focused ? '#41cd52' : '#1c242c',
            }}>
            <Text style={{fontSize: 32, color: focused ? '#101418' : '#c9d1d9'}}>{label}</Text>
        </Pressable>
    );
}

function App() {
    const [chosen, setChosen] = useState('nothing yet');

    return (
        <View style={{flex: 1, backgroundColor: '#101418', paddingLeft: 90, paddingTop: 90}}>
            <Text style={{fontSize: 56, color: '#ffffff', marginBottom: 12}}>
                React Native on webOS
            </Text>
            <Text style={{fontSize: 24, color: '#8b949e', marginBottom: 60}}>
                Arrows move focus, OK selects. Chosen: {chosen}
            </Text>

            {ITEMS.map(item => (
                <Row key={item} label={item} onChosen={setChosen} />
            ))}
        </View>
    );
}

AppRegistry.registerComponent('WebOSExample', () => App);
