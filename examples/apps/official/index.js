// React Native's own new-app screen, unmodified.
//
// This is what `react-native init` renders on a phone: @react-native/new-app-screen, using
// Image, ScrollView, Text, TouchableHighlight, useColorScheme and useWindowDimensions. It
// is here as a test of the platform rather than as a sample - if the screen React Native
// ships renders and can be driven with a remote, the port is honest.
//
// The only line that is not from the template is the setup import, which every webOS
// bundle needs before React Native's components are evaluated.
import '../../../js/setup';

import {NewAppScreen} from '@react-native/new-app-screen';
import React from 'react';
import {AppRegistry, StatusBar, StyleSheet, View, useColorScheme} from 'react-native';

function App() {
    const isDarkMode = useColorScheme() === 'dark';

    return (
        <View style={styles.container}>
            <StatusBar barStyle={isDarkMode ? 'light-content' : 'dark-content'} />
            <NewAppScreen templateFileName="App.tsx" />
        </View>
    );
}

const styles = StyleSheet.create({
    container: {
        flex: 1,
    },
});

AppRegistry.registerComponent('WebOSExample', () => App);
