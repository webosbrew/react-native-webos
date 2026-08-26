// RNTester, React Native's own gallery, on a television.
//
// This is the test that is hardest to argue with: not a sample written for this platform but
// the app React Native's own team uses to exercise every component and API it ships. It
// registers under 'RNTesterApp' upstream; the platform starts 'WebOSExample', so the shared
// app is registered under that name here. Nothing else is adapted.
//
// The sources come from a sparse checkout of facebook/react-native at the version this port
// pins, because rn-tester is not published to npm - it lives in the monorepo.
import '../js/setup';

import {AppRegistry} from 'react-native';
import RNTesterApp from '/tmp/claude-1000/-home-mariotaku-Projects-webosbrew-samples/e1d39ab2-a053-434c-9ecf-8a640f90441c/scratchpad/rn-src/packages/rn-tester/js/RNTesterAppShared';

AppRegistry.registerComponent('WebOSExample', () => RNTesterApp);
