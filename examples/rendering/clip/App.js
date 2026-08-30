/*
 * Does a descendant notice when the thing clipping it changes?
 *
 * The mask a view is drawn with does not come from the view. It comes from the nearest
 * clipping ancestor, resolved by walking up - WebOSView::effectiveClip - and then cached in
 * the view's own material. So a descendant has no way to find out that the ancestor it
 * resolved against has changed, and has to be told.
 *
 * Both cases here change the ancestor and NOTHING ELSE: no size, no position, no layout.
 * That matters, because a clip change normally arrives alongside a geometry change, which
 * marks children dirty for its own reasons and hides the bug.
 *
 *   left   overflow flips between 'hidden' and 'visible'
 *   right  the container keeps clipping, at a different corner radius
 *
 * The orange bar is wider than its container and hangs past both rounded corners, so it is
 * obvious whether it is being masked and to what shape. Press either card to toggle it.
 */
import React, {useState} from 'react';
import {Pressable, Text, View} from 'react-native';

function Card({title, label, overflow, radius, onPress, testID}) {
  return (
    <Pressable onPress={onPress} testID={testID} style={{margin: 20}}>
      <Text style={{color: '#ccc', fontSize: 16, marginBottom: 6}}>{title}</Text>
      <View
        style={{
          width: 260, height: 120, borderRadius: radius, overflow,
          backgroundColor: '#2a3550',
        }}>
        {/* Wider than the container and offset, so it hangs past both corners. */}
        <View
          style={{
            position: 'absolute', left: -30, top: 30, width: 320, height: 60,
            backgroundColor: '#e07020',
          }}
        />
      </View>
      <Text style={{color: '#7a8', fontSize: 14, marginTop: 6}}>{label}</Text>
    </Pressable>
  );
}

export default function App() {
  const [hidden, setHidden] = useState(true);
  const [radius, setRadius] = useState(50);

  return (
    <View style={{flex: 1, backgroundColor: '#111', padding: 20}}>
      <View style={{flexDirection: 'row'}}>
        <Card
          testID="overflow"
          title="overflow, toggled on its own"
          label={`overflow: ${hidden ? 'hidden' : 'visible'}`}
          overflow={hidden ? 'hidden' : 'visible'}
          radius={50}
          onPress={() => setHidden(h => !h)}
        />
        <Card
          testID="radius"
          title="radius, at a fixed size"
          label={`borderRadius: ${radius}`}
          overflow="hidden"
          radius={radius}
          onPress={() => setRadius(r => (r === 50 ? 8 : 50))}
        />
      </View>
      <Text style={{color: '#888', fontSize: 14, marginTop: 10}}>
        left: the bar should stop being masked. right: the mask should follow the new radius.
      </Text>
    </View>
  );
}
