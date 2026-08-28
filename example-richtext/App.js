/*
 * Per-fragment text formatting, which is what QTextLayout's format ranges carry.
 *
 * Here because the call that applies them changed: setFormats() arrived in Qt 5.6 and cost
 * two firmware generations, so TextSupport::applyFormats uses setAdditionalFormats instead,
 * which every webOS release has. Same formats, different Qt entry point - and every nested
 * <Text> in an app goes through it, so it is worth being able to see that it still works.
 */
import React from 'react';
import {Text, View} from 'react-native';

export default function App() {
  return (
    <View style={{flex: 1, backgroundColor: '#111', padding: 24}}>
      <Text style={{color: '#ccc', fontSize: 22, lineHeight: 34}}>
        plain, then <Text style={{color: '#e07020'}}>orange</Text>, then{' '}
        <Text style={{fontWeight: 'bold'}}>bold</Text>, then{' '}
        <Text style={{fontStyle: 'italic', color: '#20a0e0'}}>blue italic</Text>, then{' '}
        <Text style={{fontSize: 30, color: '#7ec850'}}>bigger green</Text>, then{' '}
        <Text style={{textDecorationLine: 'underline'}}>underlined</Text>, and plain again.
      </Text>
      <Text style={{color: '#888', fontSize: 15, marginTop: 24}}>
        Six format ranges over one layout. If they have collapsed to one font and one colour,
        applyFormats is not reaching QTextLayout.
      </Text>
    </View>
  );
}
