// A two-screen stack, written the way react-navigation's own documentation writes one.
//
// @react-navigation/stack rather than native-stack: native-stack is a thin cover over
// react-native-screens' native view managers, which are Android and Apple code, and a
// television has neither. The JavaScript stack draws its own cards out of <View> and
// Animated - both of which this platform has - so it is the one that can work here.
import React from 'react';
import {Pressable, Text, View, useWindowDimensions} from 'react-native';
import {NavigationContainer, DarkTheme} from '@react-navigation/native';
import {createStackNavigator} from '@react-navigation/stack';

const Stack = createStackNavigator();

function Button({label, onPress}) {
    const [focused, setFocused] = React.useState(false);
    return (
        <Pressable
            onFocus={() => setFocused(true)}
            onBlur={() => setFocused(false)}
            onPress={onPress}
            style={{
                width: 520, height: 78, marginBottom: 20, paddingLeft: 26, paddingTop: 20,
                borderRadius: 12, borderWidth: 2,
                borderColor: focused ? '#41cd52' : '#30363d',
                backgroundColor: focused ? '#152b1a' : '#161b22',
            }}>
            <Text style={{fontSize: 26, color: focused ? '#41cd52' : '#c9d1d9'}}>{label}</Text>
        </Pressable>
    );
}

function Screen({title, children}) {
    const {width, height} = useWindowDimensions();
    return (
        <View style={{flex: 1, backgroundColor: '#0d1117', paddingLeft: 90, paddingTop: 60}}>
            <Text style={{fontSize: 42, color: '#ffffff', marginBottom: 8}}>{title}</Text>
            <Text style={{fontSize: 20, color: '#8b949e', marginBottom: 28}}>
                {width} x {height}
            </Text>
            {children}
        </View>
    );
}

function Home({navigation}) {
    return (
        <Screen title="Home">
            <Button label="Go to Details" onPress={() => navigation.navigate('Details')} />
        </Screen>
    );
}

function Details({navigation}) {
    return (
        <Screen title="Details">
            <Button label="Push another Details" onPress={() => navigation.push('Details')} />
            <Button label="Back to Home" onPress={() => navigation.popToTop()} />
            <Text style={{fontSize: 22, color: '#8b949e'}}>
                The remote's Back button pops this screen. At the root it leaves the app.
            </Text>
        </Screen>
    );
}

export default function App() {
    return (
        <NavigationContainer theme={DarkTheme}>
            <Stack.Navigator screenOptions={{headerShown: false}}>
                <Stack.Screen name="Home" component={Home} />
                <Stack.Screen name="Details" component={Details} />
            </Stack.Navigator>
        </NavigationContainer>
    );
}
