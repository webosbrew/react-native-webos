import ThemeDecorator from '@enact/limestone/ThemeDecorator';
import Button from '@enact/limestone/Button';
import Switch from '@enact/limestone/Switch';
import Spinner from '@enact/limestone/Spinner';
import {InputField} from '@enact/limestone/Input';

// The same four controls, in the same order, at the same offsets as the React Native side.
// Nothing is styled: every control is Limestone's own default, which is the comparison.
const row = {display: 'flex', alignItems: 'center', height: 120, paddingLeft: 60};
const label = {width: 360, color: '#b3b3b3', fontSize: 30};

const App = (props) => (
	<div {...props} style={{background: '#111111', width: 1920, height: 1080, paddingTop: 60}}>
		<div style={{...row, height: 90}}>
			<span style={{color: '#8b949e', fontSize: 27}}>Enact / Limestone, unstyled</span>
		</div>
		<div style={row}>
			<span style={label}>Button</span>
			<Button>unstyled button</Button>
		</div>
		<div style={row}>
			<span style={label}>Switch</span>
			<Switch selected />
		</div>
		<div style={row}>
			<span style={label}>Spinner</span>
			<Spinner />
		</div>
		<div style={row}>
			<span style={label}>InputField</span>
			<InputField placeholder="unstyled input" />
		</div>
	</div>
);

export default ThemeDecorator(App);
