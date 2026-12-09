import React from 'react';
import { StyleSheet, View } from 'react-native';
import { Spline } from 'lucide-react-native';
import PressableScale from '../../../components/PressableScale';
import { colors, space } from '../../../styles/tokens';
import CurveBoard from './CurveBoard';
import EditField from './EditField';
import EditGroup from './EditGroup';
import EditSlider from './EditSlider';
import { CURVE_CHANNELS, PARAMETRIC_ROWS, curveOf, curveStroke } from './curveMath';
import { parametricPatch } from './sliderMath';

// EditSliders.jsx:819-874. Parametric sliders, channel dots, point curve.
export default function CurvesGroup({ source, open, onToggle, patch, disabled, onCurvePoints }) {
  const channel = source.curves?.channel || 'luma';
  const off = disabled || source.curvesOn === false;
  return (
    <EditGroup
      title="Curves"
      Icon={Spline}
      open={open}
      onToggle={onToggle}
      enabled={source.curvesOn !== false}
      disabled={disabled}
      onEnabled={() => patch({ curvesOn: source.curvesOn === false })}
      onReset={() => patch({ curves: { channel: 'luma' }, parametric: {}, curvesOn: true })}
    >
      <EditField>Parametric</EditField>
      {PARAMETRIC_ROWS.map(([label, key]) => (
        <EditSlider
          key={key}
          label={label}
          value={source.parametric?.[key] || 0}
          disabled={off}
          onChange={amount => patch(parametricPatch(source.parametric, key, amount))}
        />
      ))}
      <View style={styles.dots} accessibilityRole="tablist">
        {CURVE_CHANNELS.map(row => {
          const on = channel === row.id;
          return (
            <PressableScale
              key={row.id}
              accessibilityRole="tab"
              accessibilityLabel={row.label}
              accessibilityState={{ selected: on }}
              onPress={() => patch({ curves: { ...source.curves, channel: row.id } })}
              style={[styles.dot, styles[row.id], on && styles.dotOn]}
            >
              {row.id === 'luma' ? <View style={styles.lumaCore} /> : null}
            </PressableScale>
          );
        })}
      </View>
      <CurveBoard points={curveOf(source, channel)} stroke={curveStroke(channel)} onChange={onCurvePoints} />
    </EditGroup>
  );
}

const styles = StyleSheet.create({
  dots: { flexDirection: 'row', alignItems: 'center', gap: space.s8, paddingVertical: space.s8 },
  luma: { backgroundColor: '#1c1c1c' },
  red: { backgroundColor: '#e24a4a' },
  green: { backgroundColor: '#3ecf62' },
  blue: { backgroundColor: '#4a78e8' },
  dot: {
    width: 28,
    height: 28,
    borderRadius: 14,
    alignItems: 'center',
    justifyContent: 'center',
    borderWidth: 2,
    borderColor: 'transparent',
  },
  dotOn: { borderColor: colors.textPrimary },
  lumaCore: { width: 12, height: 12, borderRadius: 6, backgroundColor: '#f4f4f4' },
});
