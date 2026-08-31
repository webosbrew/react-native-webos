import '../../../js/setup';
import {AppRegistry} from 'react-native';
import App, {EXAMPLES, exampleComponent} from './App';

// One surface per example, named after its key, so a run picks one with --component. The
// names are deliberately the upstream example's own rather than anything invented here.
const NAMES = {
  focusguide: 'TVFocusGuide',
  autofocus: 'TVFocusGuideAutoFocus',
  nextfocus: 'DirectionalNextFocus',
  dynamicnextfocus: 'DynamicDirectionalNextFocus',
  tvevent: 'TVEventHandler',
  textscroll: 'TVTextScrollView',
};

for (const key of Object.keys(EXAMPLES)) {
  AppRegistry.registerComponent(NAMES[key], () => exampleComponent(key));
}
AppRegistry.registerComponent('WebOSExample', () => App);
