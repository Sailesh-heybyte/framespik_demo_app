import React from 'react';
import { StyleSheet, View } from 'react-native';
import AppText from '../../components/AppText';
import { colors, radius, space } from '../../styles/tokens';

export default function SetupStep({ number, title, text }) {
  return (
    <View style={styles.row}>
      <View style={styles.number}>
        <AppText variant="caption" tone="inverse">
          {number}
        </AppText>
      </View>
      <View style={styles.texts}>
        <AppText variant="label">{title}</AppText>
        <AppText variant="small" tone="secondary" selectable>
          {text}
        </AppText>
      </View>
    </View>
  );
}

const styles = StyleSheet.create({
  row: { flexDirection: 'row', gap: space.s12 },
  number: {
    width: 22,
    aspectRatio: 1,
    marginTop: space.s2,
    borderRadius: radius.full,
    alignItems: 'center',
    justifyContent: 'center',
    backgroundColor: colors.bgInverse,
  },
  texts: { flex: 1, gap: space.s2 },
});
