import React from 'react';
import { StyleSheet, View } from 'react-native';
import { Eye, Pipette } from 'lucide-react-native';
import PressableScale from '../../../components/PressableScale';
import { GRADE_REGIONS, RAINBOW } from '../../../edit/desktopEditRules';
import { colors, space } from '../../../styles/tokens';
import ColorWheel from './ColorWheel';
import EditField from './EditField';
import EditGroup from './EditGroup';
import EditSlider from './EditSlider';
import EditToolButton from './EditToolButton';
import { cssHsl, gradingPatch } from './sliderMath';

// EditSliders.jsx:951-1040. Shadows, midtones, highlights, global.
export default function GradingGroup({ source, open, onToggle, patch, disabled, tool, onPickTool }) {
  const grading = source.grading || {};
  const region = grading.region || 'midtones';
  const regionValues = grading[region] || { hue: 0, sat: 0, lum: 0 };
  const regionHue = regionValues.hue || 0;
  const off = disabled || source.gradingOn === false;
  const hueTrack = `linear-gradient(90deg, ${RAINBOW})`;
  const satTrack = `linear-gradient(90deg, #b7b7bc, ${cssHsl(regionHue, 75, 52)})`;
  const setRegion = next => patch(gradingPatch(grading, next));
  return (
    <EditGroup
      title="Color Grading"
      Icon={Pipette}
      open={open}
      onToggle={onToggle}
      enabled={source.gradingOn !== false}
      disabled={disabled}
      onEnabled={() => patch({ gradingOn: source.gradingOn === false })}
      onReset={() => patch({ grading: { region: 'midtones', blending: 50, balance: 0 }, gradingOn: true })}
    >
      <View style={styles.regions} accessibilityRole="tablist">
        {GRADE_REGIONS.map(row => {
          const on = region === row.id;
          return (
            <PressableScale
              key={row.id}
              accessibilityRole="tab"
              accessibilityLabel={row.label}
              accessibilityState={{ selected: on }}
              onPress={() => setRegion({ region: row.id })}
              style={[styles.dot, styles[row.id], on && styles.dotOn]}
            >
              {row.id === 'global' ? <View style={styles.globalCore} /> : null}
            </PressableScale>
          );
        })}
        <EditToolButton
          label={`Pick the ${region} colour from the photo`}
          active={tool === 'grade'}
          disabled={off}
          onPress={() => onPickTool('grade')}
          Icon={Pipette}
        />
      </View>
      <View style={styles.subhead}>
        <EditField>{region}</EditField>
        <Eye size={16} strokeWidth={1.5} color={colors.textSecondary} />
      </View>
      <EditSlider
        label="Hue"
        min={0}
        max={360}
        value={regionValues.hue || 0}
        track={hueTrack}
        disabled={off}
        onChange={amount => setRegion({ [region]: { ...regionValues, hue: amount } })}
      />
      <EditSlider
        label="Saturation"
        min={0}
        max={100}
        value={regionValues.sat || 0}
        track={satTrack}
        disabled={off}
        onChange={amount => setRegion({ [region]: { ...regionValues, sat: amount } })}
      />
      <EditSlider
        label="Luminance"
        value={regionValues.lum || 0}
        disabled={off}
        onChange={amount => setRegion({ [region]: { ...regionValues, lum: amount } })}
      />
      <View style={styles.wheelRow}>
        <PressableScale
          accessibilityRole="checkbox"
          accessibilityLabel={`${region} grade`}
          accessibilityState={{ checked: regionValues.on !== false }}
          onPress={() => setRegion({ [region]: { ...regionValues, on: regionValues.on === false } })}
          style={[styles.check, regionValues.on !== false && styles.checkOn]}
        />
        <ColorWheel
          hue={regionHue}
          sat={regionValues.sat || 0}
          onChange={(hue, sat) => setRegion({ [region]: { ...regionValues, hue: Math.round(hue), sat, on: true } })}
        />
      </View>
      <EditSlider
        label="Blending"
        min={0}
        max={100}
        value={grading.blending ?? 50}
        disabled={disabled}
        onChange={amount => setRegion({ blending: amount })}
      />
      <EditSlider
        label="Balance"
        value={grading.balance || 0}
        disabled={disabled}
        onChange={amount => setRegion({ balance: amount })}
      />
    </EditGroup>
  );
}

const styles = StyleSheet.create({
  regions: { flexDirection: 'row', alignItems: 'center', gap: space.s8, paddingVertical: space.s8 },
  dot: {
    width: 28,
    height: 28,
    borderRadius: 14,
    alignItems: 'center',
    justifyContent: 'center',
    borderWidth: 2,
    borderColor: 'transparent',
  },
  shadows: { backgroundColor: '#3a3a3e' },
  midtones: { backgroundColor: '#8d8d92' },
  highlights: { backgroundColor: '#f7f7f7', borderColor: colors.borderStrong },
  global: { backgroundColor: '#1c1c1c' },
  dotOn: { borderColor: colors.textPrimary },
  globalCore: { width: 12, height: 12, borderRadius: 6, backgroundColor: '#f4f4f4' },
  subhead: { flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between' },
  wheelRow: { flexDirection: 'row', alignItems: 'flex-start', gap: space.s12, paddingVertical: space.s8 },
  check: {
    width: 16,
    height: 16,
    marginTop: space.s8,
    borderRadius: 3,
    borderWidth: 1,
    borderColor: colors.borderStrong,
    backgroundColor: colors.bgSurface,
  },
  checkOn: { backgroundColor: colors.textPrimary, borderColor: colors.textPrimary },
});
