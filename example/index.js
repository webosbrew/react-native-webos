// A television app: a list, moved with the remote.
//
// Text renders through QTextLayout and the keys arrive as DeviceEventEmitter events - see
// platform/TextLayoutManager.cpp and platform/KeyInput.h. There is no React Native
// standard for TV keys, so 'webosKey' is this platform's own channel.
// The platform's own setup has to run before React Native's components are evaluated.
import '../js/setup';

import React, {useEffect, useState} from 'react';
import {AppRegistry, DeviceEventEmitter, Text, View} from 'react-native';

const ITEMS = ['Live TV', 'Apps', 'Inputs', 'Settings'];

function App() {
    const [focused, setFocused] = useState(0);
    const [lastKey, setLastKey] = useState('-');

    useEffect(() => {
        const subscription = DeviceEventEmitter.addListener('webosKey', ({key, pressed}) => {
            if (!pressed) {
                return;
            }
            setLastKey(key);
            if (key === 'ArrowDown') {
                setFocused(current => Math.min(current + 1, ITEMS.length - 1));
            } else if (key === 'ArrowUp') {
                setFocused(current => Math.max(current - 1, 0));
            }
        });
        return () => subscription.remove();
    }, []);

    return (
        <View style={{flex: 1, backgroundColor: '#101418', paddingLeft: 90, paddingTop: 90}}>
            <Text style={{fontSize: 56, color: '#ffffff', marginBottom: 12}}>
                React Native on webOS
            </Text>
            <Text style={{fontSize: 24, color: '#8b949e', marginBottom: 60}}>
                Up and Down move the selection. Last key: {lastKey}
            </Text>

            {ITEMS.map((item, index) => (
                <View
                    key={item}
                    style={{
                        width: 620,
                        height: 96,
                        marginBottom: 20,
                        paddingLeft: 32,
                        paddingTop: 26,
                        backgroundColor: index === focused ? '#41cd52' : '#1c242c',
                    }}>
                    <Text
                        style={{
                            fontSize: 32,
                            color: index === focused ? '#101418' : '#c9d1d9',
                        }}>
                        {item}
                    </Text>
                </View>
            ))}
        </View>
    );
}

AppRegistry.registerComponent('WebOSExample', () => App);
