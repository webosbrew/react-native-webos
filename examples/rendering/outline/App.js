/*
 * outlineStyle, beside borderStyle.
 *
 * These are the same three values drawn through the same shader, so the pair is the test:
 * if a row's outline does not match its border, the outline is not reading the style. That
 * was the bug - WebOSView::applyProps read outlineColor, outlineWidth and outlineOffset and
 * never read outlineStyle at all, so it stayed Solid whatever an app asked for. It had been
 * recorded as a prop that does not arrive from JavaScript, which was wrong; it arrived, and
 * nothing looked at it.
 */
import React from 'react';
import {Text, View} from 'react-native';

const STYLES = ['solid', 'dotted', 'dashed'];

export default function App() {
  return (
    <View style={{flex: 1, backgroundColor: '#111', padding: 24}}>
      <View style={{flexDirection: 'row'}}>
        {STYLES.map(style => (
          <View key={style} style={{alignItems: 'center', marginRight: 40}}>
            <Text style={{color: '#ccc', fontSize: 16, marginBottom: 14}}>{style}</Text>
            <View
              style={{
                width: 150, height: 70, borderRadius: 14, backgroundColor: '#2a3550',
                outlineColor: '#e07020', outlineWidth: 3, outlineOffset: 6,
                outlineStyle: style,
              }}
            />
            <Text style={{color: '#666', fontSize: 13, marginTop: 16}}>outline</Text>
            <View
              style={{
                width: 150, height: 70, borderRadius: 14, marginTop: 10,
                borderColor: '#20a0e0', borderWidth: 3, borderStyle: style,
              }}
            />
            <Text style={{color: '#666', fontSize: 13, marginTop: 6}}>border</Text>
          </View>
        ))}
      </View>
    </View>
  );
}
