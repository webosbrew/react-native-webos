// A television app, written the way any React Native app is written.
//
// AppState and Linking: what an app uses to stop working when it loses the screen, and to
// hand a web address to the TV's browser. Both are React Native's own APIs; what is webOS'
// is underneath - the window's visibility, and the application manager.
// The platform's own setup has to run before React Native's components are evaluated.
import '../../../js/setup';

import {AppRegistry} from 'react-native';
import App from './App';

AppRegistry.registerComponent('WebOSExample', () => App);
