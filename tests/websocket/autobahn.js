// Drives this platform's WebSocket through the Autobahn Testsuite.
//
// Autobahn is the standard conformance suite for RFC 6455 - roughly five hundred cases
// covering framing, fragmentation, UTF-8 validation, close handshakes, ping/pong and a
// large amount of deliberate malformation. It exists because hand-written WebSocket
// implementations are usually wrong in ways that only show up against a peer that is not
// also hand-written, which is exactly the position platform/WebSocketModule.cpp is in.
//
// The suite drives the client: for each case it serves a script of frames at
// /runCase?case=N, and the client is expected to echo whatever it receives. Running it
// through React Native's WebSocket rather than against the C++ directly is deliberate -
// it tests the whole path an app actually uses, JavaScript included.
//
// Started by scripts/run-websocket-tests.sh, which brings up the fuzzing server.
import '../../js/setup';

import React, {useEffect, useState} from 'react';
import {AppRegistry, Text, View} from 'react-native';

const SERVER = global.__AUTOBAHN_SERVER__ || '127.0.0.1:9001';
const AGENT = 'react-native-webos';

function openSocket(path) {
    return new Promise((resolve, reject) => {
        const socket = new WebSocket(`ws://${SERVER}${path}`);
        socket.onopen = () => resolve(socket);
        socket.onerror = event => reject(new Error(String(event && event.message)));
    });
}

// The case count comes back as a single text message on its own connection.
function getCaseCount() {
    return new Promise((resolve, reject) => {
        const socket = new WebSocket(`ws://${SERVER}/getCaseCount`);
        socket.onmessage = event => resolve(parseInt(event.data, 10));
        socket.onerror = event => reject(new Error(String(event && event.message)));
    });
}

// One case: echo every frame back until the server closes. Bounded by a timeout, because
// a case that hangs would otherwise stall the whole run - and a hang is itself a failure
// worth seeing in the report rather than in a stuck test.
function runCase(number) {
    return new Promise(resolve => {
        const socket = new WebSocket(`ws://${SERVER}/runCase?case=${number}&agent=${AGENT}`);
        const finish = () => {
            clearTimeout(timer);
            resolve();
        };
        const timer = setTimeout(() => {
            try {
                socket.close();
            } catch (error) {}
            finish();
        }, 10000);

        socket.onmessage = event => {
            try {
                socket.send(event.data);
            } catch (error) {
                // A send that throws is a failure the report will show; keep going.
            }
        };
        socket.onclose = finish;
        socket.onerror = finish;
    });
}

function App() {
    const [status, setStatus] = useState('starting');

    useEffect(() => {
        (async () => {
            try {
                const count = await getCaseCount();
                setStatus(`running ${count} cases`);
                for (let index = 1; index <= count; index++) {
                    if (index % 25 === 0 || index === 1) {
                        setStatus(`case ${index} of ${count}`);
                    }
                    await runCase(index);
                }
                setStatus(`finished ${count} cases, writing report`);
                await openSocket(`/updateReports?agent=${AGENT}`);
                setStatus(`done: ${count} cases, report written`);
            } catch (error) {
                setStatus(`failed: ${String(error && error.message)}`);
            }
        })();
    }, []);

    return (
        <View style={{flex: 1, backgroundColor: '#0d1117', paddingLeft: 90, paddingTop: 80}}>
            <Text style={{fontSize: 40, color: '#ffffff', marginBottom: 16}}>
                WebSocket conformance
            </Text>
            <Text style={{fontSize: 26, color: '#41cd52'}}>{status}</Text>
            <Text style={{fontSize: 20, color: '#8b949e', marginTop: 20}}>server: {SERVER}</Text>
        </View>
    );
}

AppRegistry.registerComponent('WebOSExample', () => App);
