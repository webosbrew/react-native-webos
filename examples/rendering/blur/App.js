/*
 * Blurred images, mounted and unmounted repeatedly.
 *
 * This exists to reproduce one crash. A blurred image is drawn from a texture the blur pass
 * produces, and the pass used to be a member of the ITEM: the item is destroyed on the GUI
 * thread while its node is deleted later by the scene graph, so the framebuffer behind that
 * texture was freed while a batch was still queued to draw it. Nothing else in the tree
 * blurs an image in a list, which is why it was invisible - the same crash in <Text> showed
 * up two runs in three because RNTester scrolls a list of it.
 *
 * So: churn. Half the tiles swap out every 150ms, each with a different blur radius, which
 * forces the pass to rebuild its framebuffers as well as its result.
 */
import React from 'react';
import {Image, Text, View} from 'react-native';

const ICON = require('../../../assets/icon.png');

function Tile({radius}) {
  return (
    <Image
      source={ICON}
      blurRadius={radius}
      style={{width: 90, height: 90, margin: 6}}
    />
  );
}

export default function App() {
  const [tick, setTick] = React.useState(0);
  React.useEffect(() => {
    const id = setInterval(() => setTick(t => t + 1), 150);
    return () => clearInterval(id);
  }, []);

  // Which tiles exist, and how blurred, both change every tick - so tiles are constantly
  // being created and destroyed while the ones that survive re-blur at a new radius.
  const tiles = [];
  for (let i = 0; i < 12; i++) {
    if ((i + tick) % 3 === 0) {
      continue;
    }
    tiles.push(<Tile key={`${i}-${(tick + i) % 4}`} radius={2 + ((tick + i) % 12)} />);
  }

  // A fixed ladder, which the churning row above cannot be: its radii depend on the tick,
  // so two machines photographed a moment apart show different pictures and comparing them
  // measures nothing. That mistake cost an afternoon - a 5x brightness difference that was
  // two different ticks rather than two different renderers. radius 0 is the unblurred
  // control, and the rest is what a blur should do to a peak: spread it, and lower it.
  const ladder = [0, 2, 4, 6, 8, 10, 12, 14].map(r => <Tile key={`r${r}`} radius={r} />);

  return (
    <View style={{flex: 1, backgroundColor: '#111', padding: 12}}>
      <Text style={{color: '#8b949e', fontSize: 15, marginBottom: 8}}>
        blurred tiles, churned every 150ms — tick {tick}
      </Text>
      <View style={{flexDirection: 'row', flexWrap: 'wrap'}}>{tiles}</View>
      <Text style={{color: '#8b949e', fontSize: 15, marginTop: 16, marginBottom: 8}}>
        fixed ladder — radius 0, 2, 4, 6, 8, 10, 12, 14. This row is the one to photograph.
      </Text>
      <View style={{flexDirection: 'row', flexWrap: 'wrap'}}>{ladder}</View>
    </View>
  );
}
