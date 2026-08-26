// Borders and corner radii, large enough that a wrong pixel is a visible one.
//
// Small spinners hide the difference between an arc and a chamfered square; 240 points does
// not. Each row is the same box drawn a different way, so that what changes is only the
// thing under test.
import React from 'react';
import {Text, View} from 'react-native';

const SIZE = 240;

function Case({label, style}) {
    return (
        <View style={{alignItems: 'center', marginRight: 40}}>
            <View style={[{width: SIZE, height: SIZE}, style]} />
            <Text style={{fontSize: 18, color: '#8b949e', marginTop: 8}}>{label}</Text>
        </View>
    );
}

export default function App() {
    return (
        <View style={{flex: 1, backgroundColor: '#0d1117', paddingLeft: 60, paddingTop: 40,
                      flexDirection: 'row'}}>
            <Case
                label="uniform, circle"
                style={{borderRadius: SIZE / 2, borderWidth: 24, borderColor: '#41cd52'}}
            />
            <Case
                label="one side clear"
                style={{borderRadius: SIZE / 2, borderWidth: 24, borderColor: '#41cd52',
                        borderTopColor: 'transparent'}}
            />
            <Case
                label="four colours"
                style={{borderRadius: SIZE / 2, borderWidth: 24,
                        borderTopColor: '#f85149', borderRightColor: '#d29922',
                        borderBottomColor: '#3fb950', borderLeftColor: '#58a6ff'}}
            />
            <Case
                label="rounded rect, mixed"
                style={{borderRadius: 48, borderWidth: 24,
                        borderTopColor: '#f85149', borderRightColor: '#d29922',
                        borderBottomColor: '#3fb950', borderLeftColor: '#58a6ff'}}
            />
        </View>
    );
}
