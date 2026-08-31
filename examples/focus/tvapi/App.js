/**
 * The TV APIs, as react-native-tvos spells them.
 *
 * useTVEventHandler: EVERY key arrives here, in the fork's event shape - including the
 * arrows that just moved the highlight. That follows Android TV, where the key dispatch
 * never consumes, rather than tvOS, where the focus engine takes directional presses first.
 * So pressing right below both moves focus AND prints a `right` event.
 *
 * hasTVPreferredFocus: where focus starts. This used to be a hook this port supplied,
 * because ReactCommon's ViewProps had no such field and the prop could not reach C++ at
 * all. Building against react-native-tvos is what changed that: it is the real prop now,
 * and an app written for Apple TV or Android TV needs no webOS-specific import for it.
 *
 * nextFocusRight: the override, and the row below is deliberately built so that geometry
 * and the prop DISAGREE. Left to right the buttons are first, second, third; the first
 * one's nextFocusRight names the third. Pressing right from "first" must land on "third",
 * skipping "second" entirely. If it lands on "second" the prop is being ignored and
 * spatial navigation is simply doing what it always did - which is exactly the failure
 * that looks like success, so this example is written to make the two tell apart.
 *
 * Try it on the host with:  --type "{play}"  or  --type "{next}"
 */
import React from 'react';
import {
  Button,
  Pressable,
  Switch,
  Text,
  TVFocusGuideView,
  View,
  findNodeHandle,
} from 'react-native';

import {useTVEventHandler} from '../../../js/TVEventHandler.webos';

export default function App() {
  const [on, setOn] = React.useState(true);
  const [events, setEvents] = React.useState([]);
  const [landedOn, setLandedOn] = React.useState('(nothing yet)');
  useTVEventHandler(evt =>
    setEvents(previous => [`${evt.eventType}  (key ${evt.key})`, ...previous].slice(0, 6)),
  );

  // nextFocus* takes a native view TAG, the way android:nextFocusUp does - so the target
  // has to be mounted before the tag exists. One state update after mount, which is the
  // standard shape for this on every platform that has the prop.
  const thirdRef = React.useRef(null);
  const [thirdTag, setThirdTag] = React.useState(null);
  const destinationRef = React.useRef(null);
  const [destinationTag, setDestinationTag] = React.useState(null);
  React.useEffect(() => {
    setThirdTag(findNodeHandle(thirdRef.current));
    setDestinationTag(findNodeHandle(destinationRef.current));
  }, []);

  const button = (label, extra) => (
    <Pressable
      {...extra}
      onFocus={() => setLandedOn(label)}
      style={({focused}) => ({
        backgroundColor: focused ? '#41cd52' : '#2a2a2a',
        paddingVertical: 14,
        paddingHorizontal: 28,
        marginRight: 20,
      })}>
      <Text style={{color: '#ffffff', fontSize: 26}}>{label}</Text>
    </Pressable>
  );

  return (
    <View style={{flex: 1, backgroundColor: '#111111', padding: 40}}>
      <Text style={{color: '#b3b3b3', fontSize: 27, marginBottom: 24}}>
        focus starts on the switch, not the button — hasTVPreferredFocus
      </Text>
      <View style={{flexDirection: 'row', alignItems: 'center', marginBottom: 30}}>
        <Button title="first focusable" onPress={() => {}} />
        <View style={{width: 40}} />
        <View accessible hasTVPreferredFocus>
          <Switch value={on} onValueChange={setOn} />
        </View>
      </View>

      <Text style={{color: '#b3b3b3', fontSize: 27, marginBottom: 12}}>
        right from “first” skips “second” and lands on “third” — nextFocusRight.
        right from “third” stays put — trapFocusRight on the row.
      </Text>
      <View style={{flexDirection: 'row', marginBottom: 8}}>
        {/* The trap is on the ROW, not on any button in it - which is the whole point:
            a container says the remote does not leave it sideways, and the button holding
            focus knows nothing about that. "outside" sits beyond the row and is reachable
            by geometry, so if it ever lights up the trap is not working. */}
        <View style={{flexDirection: 'row'}} trapFocusRight>
          {button('first', {nextFocusRight: thirdTag ?? undefined})}
          {button('second', {})}
          {button('third', {ref: thirdRef})}
        </View>
        {button('outside', {})}
      </View>
      <Text style={{color: '#ffffff', fontSize: 24, marginBottom: 30}}>
        focus is on: {landedOn}
      </Text>

      {/* A guide view is an empty region that focus can REACH, so that reaching it can be
          turned into going somewhere else. Right from "before the guide" crosses it and
          lands on "the destination" two rows down, which no geometry would ever choose -
          delete the destinations prop and it lands on "after the guide" instead, which is
          how the two are told apart. destinations arrives as a COMMAND rather than a prop:
          the component resolves refs to tags in an effect and calls setDestinations. */}
      <Text style={{color: '#b3b3b3', fontSize: 27, marginBottom: 12}}>
        right from “before the guide” skips past it to “the destination” — TVFocusGuideView
      </Text>
      <View style={{flexDirection: 'row', alignItems: 'center', marginBottom: 12}}>
        {button('before the guide', {})}
        <TVFocusGuideView
          style={{width: 160, height: 60}}
          destinations={destinationTag != null ? [destinationTag] : []}
        />
        {button('after the guide', {})}
      </View>
      <View style={{flexDirection: 'row', marginBottom: 30}}>
        {button('the destination', {ref: destinationRef})}
      </View>

      <Text style={{color: '#b3b3b3', fontSize: 27, marginBottom: 12}}>
        every key, including the arrows that moved focus:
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
