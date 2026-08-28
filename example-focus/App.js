/*
 * What focus looks like.
 *
 * Neither Enact theme draws an outline. Both set `outline:none` and INVERT the focused
 * control - its surface goes pale, its label near-black - and lift it on a soft shadow.
 * Inverting only makes sense for a control: painting an arbitrary <View> white would
 * obliterate whatever it contains, and most focusable things in a React Native tree are
 * arbitrary views. So this port keeps a ring for the general case and takes the half of the
 * treatment that composes with anything, the lift.
 *
 * The middle card is focused. Compare its edge with the others: a shadow below it, blurred
 * 18 and offset 12, which is Limestone's 0 24px 36px halved for 1080p.
 */
import React from 'react';
import {Pressable, Text, View} from 'react-native';

function Card({label}) {
  return (
    // The radius is on the PRESSABLE, because the pressable is what takes focus and the
    // ring is drawn around whatever is focused. Putting it on a child instead - which is
    // the obvious way to write this - gives a square ring around a rounded card, correctly.
    <Pressable
      accessible
      style={{
        margin: 20, width: 190, height: 120, borderRadius: 18,
        backgroundColor: '#5b5d66', alignItems: 'center', justifyContent: 'center',
      }}>
      <Text style={{color: '#ffffff', fontSize: 22}}>{label}</Text>
    </Pressable>
  );
}

export default function App() {
  return (
    <View style={{flex: 1, backgroundColor: '#1a1a1a', padding: 20}}>
      <View style={{flexDirection: 'row'}}>
        <Card label="one" />
        <Card label="two" />
        <Card label="three" />
      </View>
    </View>
  );
}
