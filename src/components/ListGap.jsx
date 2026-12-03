import React from 'react';
import { StyleSheet, View } from 'react-native';
import { space } from '../styles/tokens';

// Space between list rows.
export default function ListGap() {
  return <View style={styles.gap} />;
}

const styles = StyleSheet.create({ gap: { height: space.s8 } });
