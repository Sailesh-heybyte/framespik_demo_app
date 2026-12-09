import React, { useRef } from 'react';
import { PanResponder, StyleSheet, View } from 'react-native';
import Svg, { Circle, Defs, Path, RadialGradient, Stop } from 'react-native-svg';
import { RAINBOW } from '../../../edit/desktopEditRules';
import { colors } from '../../../styles/tokens';

const STOPS = RAINBOW.split(',').map(part => part.trim());
const SLICES = 72;

function hexToRgb(hex) {
  return [parseInt(hex.slice(1, 3), 16), parseInt(hex.slice(3, 5), 16), parseInt(hex.slice(5, 7), 16)];
}

function sliceColor(t) {
  const scaled = t * (STOPS.length - 1);
  const index = Math.min(STOPS.length - 2, Math.floor(scaled));
  const mix = scaled - index;
  const a = hexToRgb(STOPS[index]);
  const b = hexToRgb(STOPS[index + 1]);
  const rgb = a.map((value, channel) => Math.round(value + (b[channel] - value) * mix));
  return `rgb(${rgb[0]}, ${rgb[1]}, ${rgb[2]})`;
}

function wedge(cx, cy, radius, a0, a1) {
  const large = a1 - a0 > Math.PI ? 1 : 0;
  const x0 = cx + radius * Math.cos(a0);
  const y0 = cy + radius * Math.sin(a0);
  const x1 = cx + radius * Math.cos(a1);
  const y1 = cy + radius * Math.sin(a1);
  return `M ${cx} ${cy} L ${x0} ${y0} A ${radius} ${radius} 0 ${large} 1 ${x1} ${y1} Z`;
}

/** EditSliderControls.jsx ColorWheel apply() (405-413). Hue is degrees, sat is 0..100. */
export function wheelSample(locationX, locationY, width, height) {
  const dx = locationX - width / 2;
  const dy = locationY - height / 2;
  const radius = width / 2;
  const nextHue = (Math.atan2(dy, dx) * 180) / Math.PI;
  const nextSat = Math.round(Math.min(1, Math.hypot(dx, dy) / radius) * 100);
  return [(nextHue + 360) % 360, nextSat];
}

// Desktop ColorWheel (EditSliderControls.jsx:402). Hue 0 sits on the right, matching atan2.
export default function ColorWheel({ hue, sat, onChange }) {
  const box = useRef({ width: 1, height: 1 });
  const dragging = useRef(false);
  const onChangeRef = useRef(onChange);
  onChangeRef.current = onChange;
  const angle = ((hue || 0) * Math.PI) / 180;
  const reach = (Number(sat) || 0) / 100;
  const pipStyle = {
    left: `${50 + Math.cos(angle) * reach * 46}%`,
    top: `${50 + Math.sin(angle) * reach * 46}%`,
  };

  const responder = useRef(
    PanResponder.create({
      onStartShouldSetPanResponder: () => true,
      onMoveShouldSetPanResponder: () => true,
      onPanResponderTerminationRequest: () => false,
      onPanResponderGrant: event => {
        dragging.current = true;
        const { width, height } = box.current;
        if (!width) return;
        const [nextHue, nextSat] = wheelSample(event.nativeEvent.locationX, event.nativeEvent.locationY, width, height);
        onChangeRef.current(nextHue, nextSat);
      },
      onPanResponderMove: event => {
        if (!dragging.current) return;
        const { width, height } = box.current;
        if (!width) return;
        const [nextHue, nextSat] = wheelSample(event.nativeEvent.locationX, event.nativeEvent.locationY, width, height);
        onChangeRef.current(nextHue, nextSat);
      },
      onPanResponderRelease: () => {
        dragging.current = false;
      },
      onPanResponderTerminate: () => {
        dragging.current = false;
      },
    }),
  ).current;

  return (
    <View
      style={styles.wheel}
      onLayout={event => {
        box.current = {
          width: event.nativeEvent.layout.width || 1,
          height: event.nativeEvent.layout.height || 1,
        };
      }}
      {...responder.panHandlers}
    >
      <Svg width="100%" height="100%" viewBox="0 0 100 100">
        <Defs>
          <RadialGradient id="wheelWash" cx="50%" cy="50%" r="50%">
            <Stop offset="0" stopColor="#ffffff" stopOpacity="1" />
            <Stop offset="0.68" stopColor="#ffffff" stopOpacity="0" />
          </RadialGradient>
        </Defs>
        {Array.from({ length: SLICES }, (_, index) => {
          const a0 = (index / SLICES) * Math.PI * 2;
          const a1 = ((index + 1) / SLICES) * Math.PI * 2;
          return <Path key={index} d={wedge(50, 50, 50, a0, a1)} fill={sliceColor(index / SLICES)} />;
        })}
        <Circle cx="50" cy="50" r="50" fill="url(#wheelWash)" />
      </Svg>
      <View
        pointerEvents="none"
        style={[styles.pip, pipStyle]}
      />
    </View>
  );
}

const styles = StyleSheet.create({
  wheel: { width: '72%', aspectRatio: 1 },
  pip: {
    position: 'absolute',
    width: 14,
    height: 14,
    marginLeft: -7,
    marginTop: -7,
    borderRadius: 7,
    borderWidth: 2,
    borderColor: colors.bgSurface,
    backgroundColor: 'transparent',
  },
});
