// A television app, written the way any React Native app is written.
//
// <FlatList> is the test that matters here: it is JavaScript over <ScrollView>, and it
// decides which rows exist from onScroll and onLayout. A platform that scrolls without
// reporting it renders the first screenful and then nothing.
// The platform's own setup has to run before React Native's components are evaluated.
import '../js/setup';

import React, {useState} from 'react';
import {AppRegistry, FlatList, Pressable, Text, View} from 'react-native';

const ROWS = Array.from({length: 200}, (unused, index) => ({
    key: String(index),
    title: `Row ${index + 1}`,
}));

function Row({title, onChosen}) {
    const [focused, setFocused] = useState(false);
    return (
        <Pressable
            onFocus={() => setFocused(true)}
            onBlur={() => setFocused(false)}
            onPress={() => onChosen(title)}
            style={{
                height: 84,
                marginBottom: 16,
                paddingLeft: 28,
                paddingTop: 22,
                borderRadius: 12,
                borderWidth: 2,
                borderColor: focused ? '#41cd52' : '#30363d',
                backgroundColor: focused ? '#152b1a' : '#161b22',
            }}>
            <Text style={{fontSize: 30, color: focused ? '#41cd52' : '#c9d1d9'}}>{title}</Text>
        </Pressable>
    );
}

function App() {
    const [chosen, setChosen] = useState('nothing yet');
    const [visible, setVisible] = useState(0);

    return (
        <View style={{flex: 1, backgroundColor: '#0d1117', paddingLeft: 90, paddingTop: 60}}>
            <Text style={{fontSize: 44, color: '#ffffff', marginBottom: 6}}>
                FlatList, 200 rows
            </Text>
            <Text style={{fontSize: 22, color: '#8b949e', marginBottom: 28}}>
                Arrows move focus, OK selects. Chosen: {chosen} · rendered: {visible}
            </Text>

            <FlatList
                style={{width: 760, height: 800}}
                data={ROWS}
                renderItem={({item}) => <Row title={item.title} onChosen={setChosen} />}
                onViewableItemsChanged={({viewableItems}) => setVisible(viewableItems.length)}
            />
        </View>
    );
}

AppRegistry.registerComponent('WebOSExample', () => App);
