import React from 'react';
import { StyleSheet, View } from 'react-native';
import AppText from '../../components/AppText';
import Chip from './Chip';
import { space } from '../../styles/tokens';

// The desktop's stop bars (Auto Selection, Blur): one choice, with the chosen stop's hint below.
export default function StopRow({ title, stops, value, onPick }) {
  const current = stops.find(stop => stop.id === value);
  return (
    <View style={styles.root}>
      <AppText variant="label">{title}</AppText>
      <View style={styles.row}>
        {stops.map(stop => (
          <Chip key={stop.id} label={stop.label} isOn={stop.id === value} onPress={() => onPick(stop.id)} />
        ))}
      </View>
      {current?.hint ? (
        <AppText variant="small" tone="secondary">
          {current.hint}
        </AppText>
      ) : null}
    </View>
  );
}

const styles = StyleSheet.create({
  root: { gap: space.s8 },
  row: { flexDirection: 'row', flexWrap: 'wrap', gap: space.s8 },
});
