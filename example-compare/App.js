/*
 * The React Native half of a side-by-side against Enact/Limestone.
 *
 * Same four controls, same order, same offsets, and - the point - nothing styled. Every
 * control is this port's own default, which is what the defaults work was for. Its twin
 * lives in the scratchpad as an Enact app and runs on the same television, so the two
 * screenshots can be laid next to each other.
 */
import React from 'react';
import {ActivityIndicator, Button, Switch, Text, TextInput, View} from 'react-native';

const row = {flexDirection: 'row', alignItems: 'center', height: 120, paddingLeft: 60};
const label = {width: 360, color: '#b3b3b3', fontSize: 30};

export default function App() {
  const [on, setOn] = React.useState(true);
  return (
    <View style={{flex: 1, backgroundColor: '#111111', paddingTop: 60}}>
      <View style={{...row, height: 90}}>
        <Text style={{color: '#8b949e', fontSize: 27}}>
          React Native for webOS, unstyled
        </Text>
      </View>
      <View style={row}>
        <Text style={label}>Button</Text>
        <Button title="unstyled button" onPress={() => {}} />
      </View>
      <View style={row}>
        <Text style={label}>Switch</Text>
        <Switch value={on} onValueChange={setOn} />
        <View style={{width: 24}} />
        <Switch value={false} onValueChange={() => {}} />
      </View>
      <View style={row}>
        <Text style={label}>Spinner</Text>
        <ActivityIndicator />
      </View>
      <View style={row}>
        <Text style={label}>TextInput</Text>
        <TextInput placeholder="unstyled input" />
      </View>
    </View>
  );
}
