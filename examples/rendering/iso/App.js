/*
 * isolation: isolate.
 *
 * CSS says a blended element composites against its BACKDROP, and that `isolation: isolate`
 * on an ancestor makes that ancestor's own group the backdrop instead of everything painted
 * behind it. Without somewhere to render the group, a renderer cannot tell the difference -
 * which is why this port read the prop and ignored it for a long time.
 *
 * Both cards below are identical apart from the one word. The blended square is
 * plus-lighter, which is additive, so what it lands on is obvious:
 *
 *   left    no isolation - where the square overlaps the bright stripe painted behind the
 *           card, it adds to it and blows out
 *   right   isolation: isolate - the card is composited on its own first, so the square
 *           has nothing behind it to add to and stays its own colour throughout
 *
 * If the two look the same, isolation is doing nothing.
 */
import React from 'react';
import {Text, View} from 'react-native';

function Card({isolate}) {
  return (
    <View style={{alignItems: 'center', marginRight: 40}}>
      <Text style={{color: '#ccc', fontSize: 16, marginBottom: 10}}>
        {isolate ? "isolation: 'isolate'" : 'no isolation'}
      </Text>
      <View
        style={{
          // TRANSPARENT on purpose: with an opaque background the square blends
          // against that in both cards and the stripe never takes part, which is how the
          // first version of this test managed to show no difference at all.
          width: 220, height: 120,
          ...(isolate ? {isolation: 'isolate'} : null),
        }}>
        <View
          style={{
            position: 'absolute', left: 40, top: 30, width: 140, height: 60,
            backgroundColor: '#e07020', mixBlendMode: 'plus-lighter',
          }}
        />
      </View>
    </View>
  );
}

export default function App() {
  return (
    <View style={{flex: 1, backgroundColor: '#111', paddingTop: 30, paddingLeft: 30}}>
      {/* A bright stripe behind both cards: the thing an un-isolated blend picks up. */}
      <View
        style={{
          position: 'absolute', left: 0, right: 0, top: 100, height: 70,
          backgroundColor: '#d8d0c0',
        }}
      />
      <View style={{flexDirection: 'row'}}>
        <Card isolate={false} />
        <Card isolate={true} />
      </View>
    </View>
  );
}
