import React, { useRef } from 'react';
import { PanResponder, StyleSheet, View } from 'react-native';
import AppText from '../../../components/AppText';
import { colors, space } from '../../../styles/tokens';
import SliderTrack from './SliderTrack';
import { sliderAmount, sliderFromRatio, sliderReset, sliderText } from './sliderMath';

// Desktop Slider (EditSliderControls.jsx:157). min -100, max 100, step 1 unless passed.
export default function EditSlider({
  label,
  value,
  min = -100,
  max = 100,
  step = 1,
  text,
  track,
  disabled = false,
  onChange,
}) {
  const amount = sliderAmount(value, min);
  const shown = text ?? sliderText(amount);
  const visual = Math.max(min, Math.min(max, amount));
  const ratio = max === min ? 0 : (visual - min) / (max - min);
  const thumbStyle = { left: `${ratio * 100}%` };
  const widthRef = useRef(1);
  const propsRef = useRef({ onChange, min, max, step, disabled });
  propsRef.current = { onChange, min, max, step, disabled };
  const lastTap = useRef(0);
  const skip = useRef(false);

  const responder = useRef(
    PanResponder.create({
      onStartShouldSetPanResponder: () => !propsRef.current.disabled,
      onMoveShouldSetPanResponder: () => !propsRef.current.disabled,
      onPanResponderTerminationRequest: () => false,
      onPanResponderGrant: event => {
        const props = propsRef.current;
        if (props.disabled) return;
        const now = Date.now();
        if (now - lastTap.current < 400) {
          lastTap.current = 0;
          skip.current = true;
          props.onChange(sliderReset(props.min, props.max));
          return;
        }
        lastTap.current = now;
        skip.current = false;
        const { min: low, max: high, step: stride, onChange: commit } = props;
        commit(sliderFromRatio(event.nativeEvent.locationX / (widthRef.current || 1), low, high, stride));
      },
      onPanResponderMove: event => {
        const props = propsRef.current;
        if (skip.current || props.disabled) return;
        const across = event.nativeEvent.locationX / (widthRef.current || 1);
        props.onChange(sliderFromRatio(across, props.min, props.max, props.step));
      },
      onPanResponderRelease: () => {
        skip.current = false;
      },
      onPanResponderTerminate: () => {
        skip.current = false;
      },
    }),
  ).current;

  return (
    <View
      style={[styles.row, disabled && styles.off]}
      accessibilityLabel={label}
      accessibilityRole="adjustable"
      accessibilityState={{ disabled }}
      accessibilityValue={{ min, max, now: Math.round(amount) }}
    >
      <AppText variant="body" tone="secondary" numberOfLines={1} style={styles.label}>
        {label}
      </AppText>
      <View
        style={styles.hit}
        onLayout={event => {
          widthRef.current = event.nativeEvent.layout.width || 1;
        }}
        {...responder.panHandlers}
      >
        <SliderTrack track={track} />
        <View pointerEvents="none" style={[styles.thumb, thumbStyle]} />
      </View>
      <AppText variant="small" tone="tertiary" style={styles.value}>
        {shown}
      </AppText>
    </View>
  );
}

const styles = StyleSheet.create({
  row: { flexDirection: 'row', alignItems: 'center', gap: space.s8, paddingVertical: space.s8 },
  off: { opacity: 0.4 },
  label: { width: 104 },
  hit: { flex: 1, height: 28, justifyContent: 'center' },
  thumb: {
    position: 'absolute',
    width: 16,
    height: 16,
    marginLeft: -8,
    marginTop: -8,
    top: '50%',
    borderRadius: 8,
    borderWidth: 2,
    borderColor: colors.textPrimary,
    backgroundColor: colors.bgSurface,
  },
  value: { width: 44, textAlign: 'right', fontVariant: ['tabular-nums'] },
});
