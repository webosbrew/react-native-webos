// The smallest React Native app: one View, three coloured children. If Metro can bundle
// this for platform webos and the runtime can render it, the port is real.
// The platform's own setup has to run before React Native's components are evaluated.
import '../js/setup';

import React from 'react';
import {AppRegistry, View} from 'react-native';

function App() {
    return (
        <View style={{flex: 1, backgroundColor: '#101418'}}>
            {['#41cd52', '#1c242c', '#1c242c'].map((color, index) => (
                <View
                    key={index}
                    style={{
                        width: 620,
                        height: 96,
                        marginLeft: 90,
                        marginTop: index === 0 ? 470 : 20,
                        backgroundColor: color,
                    }}
                />
            ))}
        </View>
    );
}

AppRegistry.registerComponent('WebOSExample', () => App);
