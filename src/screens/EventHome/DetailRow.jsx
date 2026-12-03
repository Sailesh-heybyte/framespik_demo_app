import React from 'react';
import { StyleSheet, View } from 'react-native';
import AppText from '../../components/AppText';
import { colors, radius, space } from '../../styles/tokens';

// One value the photographer types into the camera: label small, value big.
export default function DetailRow({ label, value, hint }) {
  return (
    <View style={styles.tile}>
      <AppText variant="caption" tone="secondary">
        {label}
      </AppText>
      <AppText variant="title" selectable>
        {value}
      </AppText>
      {hint ? (
        <AppText variant="small" tone="tertiary">
          {hint}
        </AppText>
      ) : null}
    </View>
  );
}

const styles = StyleSheet.create({
  tile: { flex: 1, gap: space.s2, padding: space.s12, borderRadius: radius.md, backgroundColor: colors.bgSurface },
});
