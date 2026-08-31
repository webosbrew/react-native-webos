// A video, and the controls a remote needs to drive it.
//
// The point of the layout is that the video is not fullscreen and not first: it sits in a
// box with a margin, with text above it and buttons below. If the picture lands inside that
// box rather than over the whole television, the hardware plane is genuinely following
// layout rather than being switched on.
import React, {useState} from 'react';
import {Pressable, Text, View} from 'react-native';

import Video from '../../../js/Video.webos';

// A public sample the television can actually reach. The Google bucket everyone cites for
// this went 403 - worth knowing, because the pipeline reports a dead URL as
// GST_STREAM_ERROR_TYPE_NOT_FOUND, which reads like a codec problem rather than a 403.
const SOURCE =
    'https://test-videos.co.uk/vids/bigbuckbunny/mp4/h264/1080/Big_Buck_Bunny_1080_10s_5MB.mp4';

function Button({label, onPress}) {
    const [focused, setFocused] = useState(false);
    return (
        <Pressable
            onFocus={() => setFocused(true)}
            onBlur={() => setFocused(false)}
            onPress={onPress}
            style={{
                minWidth: 220, height: 64, paddingLeft: 22, paddingTop: 15, marginRight: 16,
                borderRadius: 10, borderWidth: 2,
                borderColor: focused ? '#41cd52' : '#30363d',
                backgroundColor: focused ? '#152b1a' : '#161b22',
            }}>
            <Text style={{fontSize: 22, color: focused ? '#41cd52' : '#c9d1d9'}}>{label}</Text>
        </Pressable>
    );
}

export default function App() {
    const [paused, setPaused] = useState(false);
    const [muted, setMuted] = useState(false);
    const [mode, setMode] = useState('contain');
    const [status, setStatus] = useState('loading');
    // Three separate pieces, and they were one string. onBuffer overwrote it with
    // "buffering" the moment the pipeline stalled, so the two facts onLoad carries - the
    // decoded size and the duration - were visible for a fraction of a second on a fast
    // stream and never at all on a television, where buffering always happens. What the
    // example exists to show was the first thing it threw away.
    const [natural, setNatural] = useState('?x?');
    const [duration, setDuration] = useState('?s');
    const [position, setPosition] = useState(0);
    // The imperative half of react-native-video's API. seek is a COMMAND rather than a prop
    // because that is what it is - "go to 30 seconds" is an event, and a prop would need an
    // invented token to change so the same seek could be asked for twice.
    const player = React.useRef(null);

    return (
        <View style={{flex: 1, backgroundColor: 'transparent', paddingLeft: 80, paddingTop: 40}}>
            <Text style={{fontSize: 32, color: '#ffffff', marginBottom: 6}}>Video</Text>
            <Text style={{fontSize: 20, color: '#8b949e', marginBottom: 16}}>
                {natural} · {position.toFixed(1)}s of {duration} · {status} · {mode} ·{' '}
                {muted ? 'muted' : 'sound'}
            </Text>

            {/* Deliberately inside a box with a visible border: the border is the app's own
                pixels, the picture is the plane behind them, and seeing both means the hole
                is the size it was asked to be. */}
            <View style={{width: 1120, height: 630, borderWidth: 2, borderColor: '#30363d'}}>
                <Video
                    ref={player}
                    source={{uri: SOURCE}}
                    paused={paused}
                    repeat
                    muted={muted}
                    resizeMode={mode}
                    style={{flex: 1}}
                    onLoad={event => {
                        setNatural(`${event.naturalSize.width}x${event.naturalSize.height}`);
                        setDuration(`${event.duration.toFixed(0)}s`);
                    }}
                    onProgress={({currentTime}) => setPosition(currentTime)}
                    onBuffer={({isBuffering}) => setStatus(isBuffering ? 'buffering' : 'playing')}
                    onEnd={() => setStatus('ended')}
                    onError={({error}) => setStatus('error: ' + error)}
                />
            </View>

            <View style={{flexDirection: 'row', marginTop: 20}}>
                <Button label={paused ? 'Play' : 'Pause'} onPress={() => setPaused(p => !p)} />
                <Button label={muted ? 'Unmute' : 'Mute'} onPress={() => setMuted(m => !m)} />
                <Button
                    label={mode === 'contain' ? 'Cover' : 'Contain'}
                    onPress={() => setMode(m => (m === 'contain' ? 'cover' : 'contain'))}
                />
                {/* The position readout above is what proves these did anything: it jumps.
                    A picture that looks different is not evidence, because a video is
                    different a second later anyway. */}
                <Button label="Back 5s" onPress={() => player.current?.seek(Math.max(0, position - 5))} />
                <Button label="Forward 5s" onPress={() => player.current?.seek(position + 5)} />
            </View>
        </View>
    );
}
