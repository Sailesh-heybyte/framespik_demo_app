import React from 'react';
import { StyleSheet, View } from 'react-native';
import AppText from '../../components/AppText';
import { colors, space } from '../../styles/tokens';

// One line of a face's scan data: name left, value right.
export default function FaceDataRow({ label, value }) {
  return (
    <View style={styles.row}>
      <AppText variant="body" tone="secondary">
        {label}
      </AppText>
      <AppText variant="bodyStrong" style={styles.value} numberOfLines={1}>
        {value}
      </AppText>
    </View>
  );
}

const styles = StyleSheet.create({
  row: {
    flexDirection: 'row',
    justifyContent: 'space-between',
    gap: space.s12,
    paddingVertical: space.s6,
    borderBottomWidth: StyleSheet.hairlineWidth,
    borderBottomColor: colors.borderSubtle,
  },
  value: { flexShrink: 1, textAlign: 'right' },
});
