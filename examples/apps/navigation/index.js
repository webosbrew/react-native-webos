// The ecosystem test: react-navigation, unmodified, driven by a remote control.
//
// Nothing here is webOS-specific and that is the whole point. If a navigator written for a
// phone mounts, routes, and pops on Back, then the platform underneath it is real - because
// react-navigation leans on the parts of React Native that a port is most likely to have
// faked: BackHandler, Animated, Linking, useWindowDimensions, and a working focus model.
import '../../../js/setup';

import {AppRegistry} from 'react-native';
import App from './App';

AppRegistry.registerComponent('WebOSExample', () => App);
