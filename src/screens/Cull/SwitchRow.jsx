import React from 'react';
import { StyleSheet, Switch, View } from 'react-native';
import AppText from '../../components/AppText';
import { colors, space } from '../../styles/tokens';

// A labelled on/off switch with a one-line note under it.
export default function SwitchRow({ label, note, isOn, onChange }) {
  return (
    <View style={styles.row}>
      <View style={styles.text}>
        <AppText variant="label">{label}</AppText>
        {note ? (
          <AppText variant="small" tone="secondary">
            {note}
          </AppText>
        ) : null}
      </View>
      <Switch
        value={isOn}
        onValueChange={onChange}
        trackColor={{ false: colors.borderStrong, true: colors.accent }}
        thumbColor={colors.bgSurface}
      />
    </View>
  );
}

const styles = StyleSheet.create({
  row: { flexDirection: 'row', alignItems: 'center', gap: space.s12 },
  text: { flex: 1, gap: space.s2 },
});
