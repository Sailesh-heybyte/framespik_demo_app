import React, { useId } from 'react';
import { StyleSheet, View } from 'react-native';
import Svg, { Defs, LinearGradient, Rect, Stop } from 'react-native-svg';
import { colors, radius } from '../../../styles/tokens';
import { gradientStops } from './sliderMath';

// The thin track behind a slider thumb. Stops come from the desktop gradient string.
export default function SliderTrack({ track }) {
  const raw = useId();
  const id = `track${raw.replace(/[^a-zA-Z0-9]/g, '')}`;
  const stops = gradientStops(track);
  return (
    <View style={styles.line} pointerEvents="none">
      {stops ? (
        <Svg width="100%" height="100%">
          <Defs>
            <LinearGradient id={id} x1="0" y1="0" x2="1" y2="0">
              {stops.map(stop => (
                <Stop key={`${stop.offset}-${stop.color}`} offset={stop.offset} stopColor={stop.color} />
              ))}
            </LinearGradient>
          </Defs>
          <Rect width="100%" height="100%" fill={`url(#${id})`} />
        </Svg>
      ) : (
        <View style={styles.plain} />
      )}
    </View>
  );
}

const styles = StyleSheet.create({
  line: {
    height: 2,
    borderRadius: radius.full,
    overflow: 'hidden',
    backgroundColor: colors.borderStrong,
  },
  plain: { flex: 1, backgroundColor: colors.borderStrong },
});
