/*
 * The two television APIs react-native-tvos has that this platform did not.
 *
 * useTVEventHandler: every key the focus manager did NOT consume arrives here, in the
 * fork's event shape. The four arrows never do, because moving the highlight is what they
 * were for - which is also true on tvOS.
 *
 * useTVPreferredFocus: the hook that means what hasTVPreferredFocus means. Focus starts on
 * the switch below rather than on the button, which is first and would otherwise take it.
 *
 * Try it on the host with:  --type "{play}"  or  --type "{next}"
 */
import React from 'react';
import {Button, Switch, Text, View} from 'react-native';

import {useTVEventHandler} from '../js/TVEventHandler.webos';
import {useTVPreferredFocus} from '../js/TVFocus.webos';

export default function App() {
  const [on, setOn] = React.useState(true);
  const [events, setEvents] = React.useState([]);
  useTVEventHandler(evt =>
    setEvents(previous => [`${evt.eventType}  (key ${evt.key})`, ...previous].slice(0, 6)),
  );

  const switchRef = React.useRef(null);
  useTVPreferredFocus(switchRef);

  return (
    <View style={{flex: 1, backgroundColor: '#111111', padding: 40}}>
      <Text style={{color: '#b3b3b3', fontSize: 27, marginBottom: 24}}>
        focus starts on the switch, not the button — useTVPreferredFocus
      </Text>
      <View style={{flexDirection: 'row', alignItems: 'center', marginBottom: 30}}>
        <Button title="first focusable" onPress={() => {}} />
        <View style={{width: 40}} />
        <Switch ref={switchRef} value={on} onValueChange={setOn} />
      </View>
      <Text style={{color: '#b3b3b3', fontSize: 27, marginBottom: 12}}>
        keys the focus manager did not consume:
      </Text>
      {events.length === 0 ? (
        <Text style={{color: '#5c5c5c', fontSize: 24}}>(press play, stop, next…)</Text>
      ) : (
        events.map((line, i) => (
          <Text key={i} style={{color: i === 0 ? '#ffffff' : '#5c5c5c', fontSize: 24}}>
            {line}
          </Text>
        ))
      )}
    </View>
  );
}
