// RNTester, React Native's own gallery, on a television.
//
// This is the test that is hardest to argue with: not a sample written for this platform but
// the app React Native's own team uses to exercise every component and API it ships. It
// registers under 'RNTesterApp' upstream; the platform starts 'WebOSExample', so the shared
// app is registered under that name here. Nothing else is adapted.
//
// The sources come from a sparse checkout of facebook/react-native at the version this port
// pins, because rn-tester is not published to npm - it lives in the monorepo. `rn-tester` is
// not a package here; it is a name metro.config.js points at that checkout, which is beside
// this repo by default and anywhere RN_TESTER_PATH says otherwise.
import '../../../js/setup';

import {AppRegistry} from 'react-native';
import RNTesterApp from 'rn-tester/js/RNTesterAppShared';

AppRegistry.registerComponent('WebOSExample', () => RNTesterApp);
