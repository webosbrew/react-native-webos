// A television app, written the way any React Native app is written.
//
// WebSocket: RFC 6455 spoken over QSslSocket, because a TV has libQt5Network but no
// libQt5WebSockets. See platform/WebSocketModule.h.
// The platform's own setup has to run before React Native's components are evaluated.
import '../js/setup';

import React, {useRef, useState} from 'react';
import {AppRegistry, Pressable, Text, View} from 'react-native';

const ECHO = 'wss://echo.websocket.org';

function Button({label, onPress}) {
    const [focused, setFocused] = useState(false);
    return (
        <Pressable
            onFocus={() => setFocused(true)}
            onBlur={() => setFocused(false)}
            onPress={onPress}
            style={{
                width: 380, height: 78, marginRight: 24, paddingLeft: 26, paddingTop: 20,
                borderRadius: 12, borderWidth: 2,
                borderColor: focused ? '#41cd52' : '#30363d',
                backgroundColor: focused ? '#152b1a' : '#161b22',
            }}>
            <Text style={{fontSize: 26, color: focused ? '#41cd52' : '#c9d1d9'}}>{label}</Text>
        </Pressable>
    );
}

function App() {
    const [lines, setLines] = useState([]);
    const socketRef = useRef(null);
    const countRef = useRef(0);

    const log = text => setLines(previous => [...previous.slice(-7), text]);

    function open() {
        log('connecting to ' + ECHO);
        const socket = new WebSocket(ECHO);
        socketRef.current = socket;
        socket.onopen = () => log('open');
        socket.onmessage = event => log('received: ' + String(event.data).slice(0, 80));
        socket.onerror = event => log('error: ' + String(event.message));
        socket.onclose = event => log('closed: ' + event.code + ' ' + (event.reason || ''));
    }

    function send() {
        const socket = socketRef.current;
        if (!socket || socket.readyState !== 1) {
            log('not open (readyState ' + (socket ? socket.readyState : 'none') + ')');
            return;
        }
        const message = 'hello from webOS #' + ++countRef.current;
        socket.send(message);
        log('sent: ' + message);
    }

    return (
        <View style={{flex: 1, backgroundColor: '#0d1117', paddingLeft: 90, paddingTop: 60}}>
            <Text style={{fontSize: 42, color: '#ffffff', marginBottom: 24}}>WebSocket</Text>

            <View style={{flexDirection: 'row', marginBottom: 30}}>
                <Button label="Connect" onPress={open} />
                <Button label="Send a message" onPress={send} />
                <Button label="Close" onPress={() => socketRef.current && socketRef.current.close()} />
            </View>

            {lines.map((line, index) => (
                <Text key={index} style={{fontSize: 22, color: '#8b949e', marginBottom: 6}}>
                    {line}
                </Text>
            ))}
        </View>
    );
}

AppRegistry.registerComponent('WebOSExample', () => App);
