// A television app, written the way any React Native app is written.
//
// Search, which is what <TextInput> is for on a TV. The on-screen keyboard is LG's own,
// raised by focus rather than by a tap - see platform/WebOSTextInputView.h.
// The platform's own setup has to run before React Native's components are evaluated.
import '../js/setup';

import React, {useMemo, useState} from 'react';
import {AppRegistry, Pressable, Text, TextInput, View} from 'react-native';

const CATALOGUE = ['Arrival', 'Blade Runner', 'Children of Men', 'Dune', 'Ex Machina',
                   'Gattaca', 'Interstellar', 'Moon', 'Primer', 'Solaris', 'Stalker',
                   'The Fountain', 'Under the Skin'];

function Row({title}) {
    const [focused, setFocused] = useState(false);
    return (
        <Pressable
            onFocus={() => setFocused(true)}
            onBlur={() => setFocused(false)}
            style={{
                width: 620, height: 70, marginBottom: 12, paddingLeft: 24, paddingTop: 18,
                borderRadius: 10, borderWidth: 2,
                borderColor: focused ? '#41cd52' : '#30363d',
                backgroundColor: focused ? '#152b1a' : '#161b22',
            }}>
            <Text style={{fontSize: 26, color: focused ? '#41cd52' : '#c9d1d9'}}>{title}</Text>
        </Pressable>
    );
}

function App() {
    const [query, setQuery] = useState('');
    const results = useMemo(
        () => CATALOGUE.filter(title => title.toLowerCase().includes(query.toLowerCase())),
        [query],
    );

    return (
        <View style={{flex: 1, backgroundColor: '#0d1117', paddingLeft: 90, paddingTop: 60}}>
            <Text style={{fontSize: 42, color: '#ffffff', marginBottom: 20}}>Search</Text>

            <TextInput
                value={query}
                onChangeText={setQuery}
                placeholder="Type with the remote"
                style={{
                    width: 620, height: 76, marginBottom: 28, paddingLeft: 20,
                    fontSize: 30, color: '#ffffff',
                    borderRadius: 10, borderWidth: 2, borderColor: '#30363d',
                    backgroundColor: '#161b22',
                }}
            />

            <Text style={{fontSize: 22, color: '#8b949e', marginBottom: 18}}>
                {results.length} of {CATALOGUE.length} · query: {query || '(empty)'}
            </Text>

            {results.slice(0, 6).map(title => (
                <Row key={title} title={title} />
            ))}
        </View>
    );
}

AppRegistry.registerComponent('WebOSExample', () => App);
