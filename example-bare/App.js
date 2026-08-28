/*
 * Every widget with NOTHING set on it.
 *
 * The question this answers: on iOS a bare <Switch> is a UISwitch and on Android it is a
 * Material switch - the look comes from the OS and costs the app nothing. What is the
 * equivalent here?
 *
 * There is none. A native app on webOS has no control toolkit to bind to, so every one of
 * these is drawn by this port, and what they look like is whatever this port decided. That
 * is the thing to look at.
 */
import React from 'react';
import {
  ActivityIndicator, Button, ScrollView, Switch, Text, TextInput, View,
} from 'react-native';

function Row({label, children}) {
  return (
    <View style={{flexDirection: 'row', alignItems: 'center', marginBottom: 18}}>
      <Text style={{width: 190, color: '#8b949e', fontSize: 16}}>{label}</Text>
      {children}
    </View>
  );
}

export default function App() {
  const [on, setOn] = React.useState(true);
  return (
    <View style={{flex: 1, backgroundColor: '#0d1117', padding: 28}}>
      <Text style={{color: '#8b949e', fontSize: 15, marginBottom: 22}}>
        every control below has no style, no colour and no size set on it
      </Text>

      <Row label="<Text>">
        <Text>unstyled text</Text>
      </Row>

      <Row label="<TextInput />">
        <TextInput placeholder="unstyled input" />
      </Row>

      <Row label="<Switch />">
        <Switch value={on} onValueChange={setOn} />
      </Row>

      <Row label="<ActivityIndicator />">
        <ActivityIndicator />
      </Row>

      <Row label="<Button />">
        <Button title="unstyled button" onPress={() => {}} />
      </Row>

      <Row label="<ScrollView />">
        <ScrollView style={{height: 60, width: 300}}>
          <Text>scrolling content</Text>
          <Text>second line</Text>
          <Text>third line</Text>
        </ScrollView>
      </Row>
    </View>
  );
}
