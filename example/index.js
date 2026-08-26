// A television app, written the way any React Native app is written.
//
// This one is about images: a bundled asset, and a remote one over https. Both are decoded
// off the thread that draws - see platform/ImageLoader.h - because decoding a JPEG takes
// longer than a frame does.
// The platform's own setup has to run before React Native's components are evaluated.
import '../js/setup';

import React, {useState} from 'react';
import {AppRegistry, Image, Pressable, Text, View} from 'react-native';

// Not tiny_logo.png: that path serves an ICO despite an image/png content type.
const REMOTE = 'https://reactnative.dev/img/logo-og.png';

function Card({label, children, onPress}) {
    const [focused, setFocused] = useState(false);
    return (
        <Pressable
            onFocus={() => setFocused(true)}
            onBlur={() => setFocused(false)}
            onPress={onPress}
            style={{
                width: 360, height: 320, marginRight: 28, padding: 20,
                borderRadius: 18, borderWidth: 2,
                borderColor: focused ? '#41cd52' : '#30363d',
                backgroundColor: focused ? '#152b1a' : '#161b22',
            }}>
            <Text style={{fontSize: 24, color: focused ? '#41cd52' : '#c9d1d9', marginBottom: 14}}>
                {label}
            </Text>
            {children}
        </Pressable>
    );
}

function App() {
    const [remoteKey, setRemoteKey] = useState(0);

    return (
        <View style={{flex: 1, backgroundColor: '#0d1117', paddingLeft: 90, paddingTop: 70}}>
            <Text style={{fontSize: 44, color: '#ffffff', marginBottom: 8}}>Images</Text>
            <Text style={{fontSize: 22, color: '#8b949e', marginBottom: 36}}>
                Bundled asset and a remote one · OK reloads the remote image
            </Text>

            <View style={{flexDirection: 'row'}}>
                <Card label="Bundled (require)">
                    <Image
                        source={require('@react-native/new-app-screen/src/assets/react-light.png')}
                        style={{width: 220, height: 220}}
                        resizeMode="contain"
                    />
                </Card>

                <Card label="Remote (https)" onPress={() => setRemoteKey(key => key + 1)}>
                    <Image
                        key={remoteKey}
                        source={{uri: REMOTE + '?v=' + remoteKey}}
                        style={{width: 220, height: 220}}
                        resizeMode="contain"
                    />
                </Card>
            </View>
        </View>
    );
}

AppRegistry.registerComponent('WebOSExample', () => App);
