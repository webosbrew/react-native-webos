/**
 * A Moonlight shell: the screen a game-streaming client shows before it streams anything.
 *
 * It exists to be the REAL case for a native module - an app whose JavaScript is the whole
 * interface and whose native half is one .so doing the three things JavaScript on this
 * platform cannot do: ask which network the television is on, open two hundred sockets at
 * once, and give each of them a timeout measured in milliseconds. The module touches no Qt,
 * so it ships once for every firmware.
 *
 * Everything on this screen came back from MoonlightHost. The host list is whatever answered
 * GameStream's port on the set's own subnet; an empty list is a real answer and says so,
 * with the range that was swept and how long it took, because "nothing here" and "the module
 * did not run" have to be distinguishable from across the room.
 */
import React from 'react';
import {ScrollView, StyleSheet, Text, TurboModuleRegistry, View} from 'react-native';

const MODULE = 'MoonlightHost';

function Field({label, value}) {
  return (
    <View style={styles.field}>
      <Text style={styles.fieldLabel}>{label}</Text>
      <Text style={styles.fieldValue}>{value}</Text>
    </View>
  );
}

function Host({host}) {
  return (
    <View style={styles.host}>
      <Text style={styles.hostName}>{host.gameStream ? host.hostname : host.address}</Text>
      <Text style={styles.hostLine}>
        {host.gameStream
          ? `${host.address}  ·  GFE ${host.gfeVersion || host.appversion}  ·  ${
              host.paired ? 'paired' : 'not paired'
            }${host.currentGame && host.currentGame !== '0' ? `  ·  playing ${host.currentGame}` : ''}`
          : `${host.address}  ·  port 47989 is open but this is not a GameStream host`}
      </Text>
    </View>
  );
}

export default function App() {
  const [scan, setScan] = React.useState(null);
  const [interfaces, setInterfaces] = React.useState([]);
  const [nativeFile, setNativeFile] = React.useState('');
  const [error, setError] = React.useState(null);

  React.useEffect(() => {
    const moonlight = TurboModuleRegistry.get(MODULE);
    if (!moonlight) {
      setError(
        `TurboModuleRegistry has no ${MODULE}. The runtime refused the module, or none was ` +
          'staged in lib/modules/ - read /var/log/messages for the reason.',
      );
      return;
    }
    setNativeFile(moonlight.nativeFile());
    setInterfaces(JSON.parse(moonlight.interfaces()));
    // A Promise across the module boundary, resolved from the module's own worker thread
    // through the CallInvoker.
    moonlight
      .discover(400)
      .then(result => setScan(JSON.parse(result)))
      .catch(e => setError(String(e)));
  }, []);

  if (error) {
    return (
      <View style={[styles.screen, styles.content]}>
        <Text style={styles.title}>Moonlight</Text>
        <Text style={styles.error}>{error}</Text>
      </View>
    );
  }

  const hosts = scan ? scan.hosts : [];
  return (
    <ScrollView style={styles.screen} contentContainerStyle={styles.content}>
      <Text style={styles.title}>Moonlight</Text>
      <Text style={styles.subtitle}>game streaming, with the network layer in a native module</Text>

      {!scan ? (
        <Text style={styles.scanning}>scanning the local network…</Text>
      ) : hosts.length > 0 ? (
        <View>
          <Text style={styles.heading}>
            {hosts.length} host{hosts.length === 1 ? '' : 's'} on {scan.subnet}
          </Text>
          {hosts.map(host => (
            <Host key={host.address} host={host} />
          ))}
        </View>
      ) : (
        <Text style={styles.heading}>No GameStream host on {scan.subnet}</Text>
      )}

      {scan ? (
        <View style={styles.detail}>
          <Field label="interface" value={`${scan.interface} · ${scan.address}`} />
          <Field label="swept" value={`${scan.scanned} addresses in ${scan.elapsedMs} ms`} />
          <Field
            label="also up"
            value={interfaces.map(i => `${i.name} ${i.address}`).join('   ') || 'nothing'}
          />
        </View>
      ) : null}

      <Text style={styles.provenance}>{nativeFile}</Text>
    </ScrollView>
  );
}

const styles = StyleSheet.create({
  screen: {flex: 1, backgroundColor: '#0a0f14'},
  content: {padding: 48},
  title: {color: '#ffffff', fontSize: 64, fontWeight: 'bold'},
  subtitle: {color: '#6fbf73', fontSize: 28, marginBottom: 36},
  scanning: {color: '#9fb3c8', fontSize: 44},
  heading: {color: '#ffffff', fontSize: 46, fontWeight: 'bold', marginBottom: 18},
  host: {
    backgroundColor: '#111b24',
    borderLeftColor: '#6fbf73',
    borderLeftWidth: 8,
    padding: 20,
    marginBottom: 14,
  },
  hostName: {color: '#7ee787', fontSize: 52, fontWeight: 'bold'},
  hostLine: {color: '#c9d7e4', fontSize: 28},
  detail: {marginTop: 32},
  field: {flexDirection: 'row', alignItems: 'baseline', marginBottom: 8},
  fieldLabel: {color: '#6f8ba4', fontSize: 30, width: 200},
  fieldValue: {color: '#e6edf3', fontSize: 32, flex: 1},
  provenance: {color: '#4d647a', fontSize: 22, marginTop: 40},
  error: {color: '#ff7b72', fontSize: 34, marginTop: 24},
});
