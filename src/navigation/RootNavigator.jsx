import React from 'react';
import { NavigationContainer, DefaultTheme } from '@react-navigation/native';
import { createNativeStackNavigator } from '@react-navigation/native-stack';
import Events from '../screens/Events';
import EventHome from '../screens/EventHome';
import PhotoDetail from '../screens/PhotoDetail';
import Cull from '../screens/Cull';
import Edit from '../screens/Edit';
import { colors } from '../styles/tokens';

const Stack = createNativeStackNavigator();

const theme = { ...DefaultTheme, colors: { ...DefaultTheme.colors, background: colors.bgApp } };

export default function RootNavigator() {
  return (
    <NavigationContainer theme={theme}>
      <Stack.Navigator screenOptions={{ headerShown: false, animation: 'slide_from_right' }}>
        <Stack.Screen name="Events" component={Events} />
        <Stack.Screen name="EventHome" component={EventHome} />
        <Stack.Screen name="PhotoDetail" component={PhotoDetail} options={{ animation: 'fade_from_bottom' }} />
        <Stack.Screen name="Cull" component={Cull} />
        <Stack.Screen name="Edit" component={Edit} />
      </Stack.Navigator>
    </NavigationContainer>
  );
}
