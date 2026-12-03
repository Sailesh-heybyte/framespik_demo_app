import React from 'react';
import { StyleSheet, View } from 'react-native';
import { colors, radius, space } from '../styles/tokens';

// Soft grey card (bg/subtle, radius 20, no border), like the desktop v3 palette.
export default function Card({ style, children }) {
  return <View style={[styles.card, style]}>{children}</View>;
}

const styles = StyleSheet.create({
  card: { backgroundColor: colors.bgSubtle, borderRadius: radius.card, padding: space.s16, gap: space.s12 },
});
