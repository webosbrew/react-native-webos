// A television app, written the way any React Native app is written.
//
// There is nothing webOS-specific below: <Pressable> sets `accessible`, which is what the
// platform reads to decide the remote can land on a view, and onFocus/onBlur/onPress are
// React Native's own. The arrow keys move the highlight geometrically - see
// platform/FocusManager.h - and OK becomes a press.
// The platform's own setup has to run before React Native's components are evaluated.
import '../js/setup';

import React, {useState} from 'react';
import {AppRegistry, Pressable, Text, View} from 'react-native';

const ITEMS = ['Live TV', 'Apps', 'Inputs', 'Settings'];

function Card({label, onChosen}) {
    const [focused, setFocused] = useState(false);
    return (
        <Pressable
            onFocus={() => setFocused(true)}
            onBlur={() => setFocused(false)}
            onPress={() => onChosen(label)}
            style={{
                width: 300,
                height: 180,
                marginRight: 24,
                padding: 24,
                borderRadius: 20,
                borderWidth: 2,
                borderColor: focused ? '#41cd52' : '#30363d',
                backgroundColor: focused ? '#152b1a' : '#161b22',
            }}>
            <Text style={{fontSize: 28, color: focused ? '#41cd52' : '#c9d1d9'}}>{label}</Text>
        </Pressable>
    );
}

function App() {
    const [chosen, setChosen] = useState('nothing yet');

    return (
        <View style={{flex: 1, backgroundColor: '#0d1117', paddingLeft: 90, paddingTop: 80}}>
            <Text style={{fontSize: 52, color: '#ffffff', marginBottom: 8}}>
                React Native on webOS
            </Text>
            <Text style={{fontSize: 22, color: '#8b949e', marginBottom: 48}}>
                Arrows move focus, OK selects. Chosen: {chosen}
            </Text>

            <View style={{flexDirection: 'row', marginBottom: 56}}>
                {ITEMS.map(item => (
                    <Card key={item} label={item} onChosen={setChosen} />
                ))}
            </View>

            {/* Styling this platform now understands: per-corner radii, per-edge borders,
                and overflow clipping where a child overhangs a rounded parent. */}
            <View style={{flexDirection: 'row'}}>
                <View
                    style={{
                        width: 220, height: 140, marginRight: 24,
                        backgroundColor: '#1f6feb',
                        borderTopLeftRadius: 60, borderBottomRightRadius: 60,
                    }}
                />
                <View
                    style={{
                        width: 220, height: 140, marginRight: 24,
                        backgroundColor: '#161b22',
                        borderTopWidth: 8, borderTopColor: '#f85149',
                        borderBottomWidth: 8, borderBottomColor: '#3fb950',
                        borderLeftWidth: 8, borderLeftColor: '#a371f7',
                        borderRightWidth: 8, borderRightColor: '#d29922',
                    }}
                />
                <View
                    style={{
                        width: 220, height: 140,
                        borderRadius: 70, overflow: 'hidden',
                        backgroundColor: '#21262d',
                    }}>
                    <View style={{width: 400, height: 60, backgroundColor: '#f778ba'}} />
                </View>

                {/* transform: rotation and scale, decomposed onto QQuickItem. */}
                <View
                    style={{
                        width: 140, height: 140, marginLeft: 60,
                        backgroundColor: '#d29922', borderRadius: 16,
                        transform: [{rotate: '20deg'}, {scale: 0.8}],
                    }}
                />
            </View>
        </View>
    );
}

AppRegistry.registerComponent('WebOSExample', () => App);
