/*
 * mixBlendMode, one swatch per mode.
 *
 * Each cell is a backdrop - a three-band gradient of a dark, a mid and a light colour, so
 * that a mode which only shows on light or only on dark has somewhere to show it - with an
 * orange square blended over it. The label under each is the mode.
 *
 * The last row is the part worth watching rather than the swatches: a plain white bar and
 * an unblended orange square drawn AFTER every blended cell. If the blend equation leaked
 * out of the batch that set it, those two turn some other colour, and this is the test the
 * state-restore in WebOSBlendMode.cpp exists to pass.
 */
import React, {useState} from 'react';
import {Pressable, ScrollView, Text, View} from 'react-native';

const MODES = [
  'normal', 'multiply', 'screen', 'overlay',
  'darken', 'lighten', 'color-dodge', 'color-burn',
  'hard-light', 'soft-light', 'difference', 'exclusion',
  'hue', 'saturation', 'color', 'luminosity',
  'plus-lighter',
];

function Swatch({mode}) {
  return (
    <View style={{width: 200, alignItems: 'center', marginBottom: 12}}>
      <View style={{width: 170, height: 90, flexDirection: 'row'}}>
        <View style={{flex: 1, backgroundColor: '#202030'}} />
        <View style={{flex: 1, backgroundColor: '#7080a0'}} />
        <View style={{flex: 1, backgroundColor: '#e8e0d0'}} />
        <View
          style={{
            position: 'absolute', left: 35, top: 15, width: 100, height: 60,
            borderRadius: 10, backgroundColor: '#e07020', mixBlendMode: mode,
          }}
        />
      </View>
      <Text style={{color: '#ccc', fontSize: 14, marginTop: 4}}>{mode}</Text>
    </View>
  );
}

// A mode set on a container, not on the thing being drawn. CSS blends an element together
// with its descendants, so both squares and the label inside this wrapper should come out
// blended even though only the wrapper names a mode.
function Inherited() {
  return (
    <View style={{width: 200, alignItems: 'center'}}>
      <View style={{width: 170, height: 90, flexDirection: 'row'}}>
        <View style={{flex: 1, backgroundColor: '#202030'}} />
        <View style={{flex: 1, backgroundColor: '#7080a0'}} />
        <View style={{flex: 1, backgroundColor: '#e8e0d0'}} />
        <View
          style={{
            position: 'absolute', left: 20, top: 15, width: 130, height: 60,
            mixBlendMode: 'difference', flexDirection: 'row', alignItems: 'center',
          }}>
          <View style={{width: 55, height: 60, backgroundColor: '#e07020'}} />
          <View style={{width: 55, height: 60, backgroundColor: '#20a0e0'}} />
        </View>
      </View>
      <Text style={{color: '#ccc', fontSize: 14, marginTop: 4}}>inherited: difference</Text>
    </View>
  );
}

// A mode set on a SCROLL VIEW, toggled at run time.
//
// Two things at once. A ScrollView parents its children to a plain QQuickItem rather than to
// a React view, so the walk that tells descendants their inherited mode changed has to pass
// straight through items that are not views - stopping there would skip the contents of
// every scroll view in the tree. And plus-lighter is the one mode that needs no extension,
// so this is testable on a desktop as well as on the set.
function ScrollBlend() {
  const [on, setOn] = useState(false);
  return (
    <Pressable onPress={() => setOn(v => !v)} style={{width: 200, alignItems: 'center'}}>
      <View style={{width: 170, height: 90, flexDirection: 'row'}}>
        <View style={{flex: 1, backgroundColor: '#202030'}} />
        <View style={{flex: 1, backgroundColor: '#7080a0'}} />
        <View style={{flex: 1, backgroundColor: '#e8e0d0'}} />
        <ScrollView
          style={{
            position: 'absolute', left: 20, top: 15, width: 130, height: 60,
            mixBlendMode: on ? 'plus-lighter' : 'normal',
          }}>
          <View style={{width: 130, height: 60, backgroundColor: '#e07020'}} />
        </ScrollView>
      </View>
      <Text style={{color: '#ccc', fontSize: 14, marginTop: 4}}>
        scroll view: {on ? 'plus-lighter' : 'normal'}
      </Text>
    </Pressable>
  );
}

export default function App() {
  return (
    <View style={{flex: 1, backgroundColor: '#111', padding: 16}}>
      <View style={{flexDirection: 'row', flexWrap: 'wrap'}}>
        {MODES.map(m => <Swatch key={m} mode={m} />)}
        <Inherited />
        <ScrollBlend />
      </View>

      {/* Drawn last, and deliberately unblended. Both must come out as themselves. */}
      <View style={{flexDirection: 'row', alignItems: 'center', marginTop: 8}}>
        <View style={{width: 300, height: 40, backgroundColor: '#ffffff'}} />
        <View style={{width: 60, height: 40, backgroundColor: '#e07020', marginLeft: 12}} />
        <Text style={{color: '#888', fontSize: 14, marginLeft: 12}}>
          white and orange, unblended - these prove the equation was put back
        </Text>
      </View>
    </View>
  );
}
