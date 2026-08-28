/*
 * The widgets that used to carry an invented palette, now on Limestone's tokens.
 *
 * The Alert is the interesting one. Limestone's popups are LIGHT on a dark UI - a pale
 * panel with near-black text, the inverse of the app behind it - which is not what anyone
 * would have guessed, and is why these were worth reading out of the theme rather than
 * choosing.
 *
 * The Alert arrives after three seconds, so a grab before then shows the Switch and the
 * spinner on their own - they sit behind the alert's scrim afterwards, at 0.28 of their
 * colour, which is easy to mistake for the wrong colour if you sample it there.
 */
import React from 'react';
import {ActivityIndicator, Alert, Switch, Text, View} from 'react-native';

export default function App() {
  const [on, setOn] = React.useState(true);
  React.useEffect(() => {
    const id = setTimeout(() => {
      Alert.alert('Delete this recording?', 'It will not be possible to undo this.', [
        {text: 'Cancel'},
        {text: 'Delete', style: 'destructive'},
      ]);
    }, 3000);
    return () => clearTimeout(id);
  }, []);

  return (
    <View style={{flex: 1, backgroundColor: '#111', padding: 24}}>
      <View style={{flexDirection: 'row', alignItems: 'center'}}>
        <Text style={{color: '#b3b3b3', fontSize: 18, width: 170}}>Switch</Text>
        <Switch value={on} onValueChange={setOn} />
        <View style={{width: 24}} />
        {/* Both states, because the thumb is a different colour in each: grey off, white
            on, which is easy to get wrong from a single screenshot. */}
        <Switch value={false} onValueChange={() => {}} />
        <View style={{width: 40}} />
        <ActivityIndicator size="large" />
      </View>
    </View>
  );
}
