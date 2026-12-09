import React from 'react';
import { StyleSheet, View } from 'react-native';
import { Crosshair } from 'lucide-react-native';
import AppText from '../../../components/AppText';
import PressableScale from '../../../components/PressableScale';
import { HSL_COLORS } from '../../../edit/desktopEditRules';
import { colors, space } from '../../../styles/tokens';
import EditField from './EditField';
import EditGroup from './EditGroup';
import EditSlider from './EditSlider';
import EditToolButton from './EditToolButton';
import { grayMixerPatch, hslPatch } from './sliderMath';

const TABS = [
  ['hue', 'Hue'],
  ['saturation', 'Saturation'],
  ['luminance', 'Luminance'],
  ['all', 'All'],
];

function hslTrack(row, channel) {
  if (channel === 'saturation') return `linear-gradient(90deg, ${row.sat})`;
  if (channel === 'luminance') return 'linear-gradient(90deg, #2c2c2c, #f3f3f3)';
  return `linear-gradient(90deg, ${row.hue})`;
}

// EditSliders.jsx:876-949. HSL, or B&W Mix when the profile is monochrome.
export default function HslGroup({ source, open, onToggle, patch, disabled, tool, onPickTool }) {
  const mono = source.profile === 'monochrome' || source.monochrome;
  const hsl = source.hsl || {};
  const tab = hsl.tab || 'hue';
  const off = disabled || source.hslOn === false;
  const channels = tab === 'all' ? ['hue', 'saturation', 'luminance'] : [tab];
  return (
    <EditGroup
      title={mono ? 'B&W Mix' : 'HSL'}
      Icon={Crosshair}
      open={open}
      onToggle={onToggle}
      enabled={source.hslOn !== false}
      disabled={disabled}
      onEnabled={() => patch({ hslOn: source.hslOn === false })}
      onReset={() => patch(mono ? { grayMixer: {}, hslOn: true } : { hsl: { tab: 'hue' }, hslOn: true })}
    >
      {mono ? (
        HSL_COLORS.map(row => (
          <EditSlider
            key={row.id}
            label={row.label}
            value={source.grayMixer?.[row.id] || 0}
            disabled={off}
            track={`linear-gradient(90deg, ${row.sat})`}
            onChange={amount => patch(grayMixerPatch(source.grayMixer, row.id, amount))}
          />
        ))
      ) : (
        <>
          <View style={styles.tabs} accessibilityRole="tablist">
            {TABS.map(([id, label]) => {
              const on = tab === id;
              return (
                <PressableScale
                  key={id}
                  accessibilityRole="tab"
                  accessibilityState={{ selected: on }}
                  onPress={() => patch({ hsl: { ...hsl, tab: id } })}
                  style={[styles.tab, on && styles.tabOn]}
                >
                  <AppText variant="caption" tone={on ? 'primary' : 'tertiary'}>
                    {label}
                  </AppText>
                </PressableScale>
              );
            })}
            <EditToolButton
              label="Target adjustment: drag up or down on a colour in the photo"
              active={tool === 'hsl'}
              disabled={off}
              onPress={() => onPickTool('hsl')}
              Icon={Crosshair}
            />
          </View>
          {channels.map(channel => (
            <View key={channel}>
              {tab === 'all' ? <EditField>{channel}</EditField> : null}
              {HSL_COLORS.map(row => (
                <EditSlider
                  key={`${channel}-${row.id}`}
                  label={row.label}
                  value={hsl[row.id]?.[channel] || 0}
                  disabled={off}
                  track={hslTrack(row, channel)}
                  onChange={amount => patch(hslPatch(hsl, row.id, channel, amount))}
                />
              ))}
            </View>
          ))}
        </>
      )}
    </EditGroup>
  );
}

const styles = StyleSheet.create({
  tabs: { flexDirection: 'row', alignItems: 'center', flexWrap: 'wrap', gap: space.s4 },
  tab: { paddingVertical: space.s8, paddingHorizontal: space.s8 },
  tabOn: { borderBottomWidth: 2, borderBottomColor: colors.textPrimary },
});
