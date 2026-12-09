import React, { useRef, useState } from 'react';
import { ScrollView, StyleSheet } from 'react-native';
import { OPEN_AT_START } from '../../edit/desktopEditRules';
import { space } from '../../styles/tokens';
import CurvesGroup from './sliders/CurvesGroup';
import GradingGroup from './sliders/GradingGroup';
import HslGroup from './sliders/HslGroup';
import LightGroup from './sliders/LightGroup';
import PresenceGroup from './sliders/PresenceGroup';
import WhiteBalanceGroup from './sliders/WhiteBalanceGroup';
import { mergeGrade } from './sliders/sliderMath';

/*
 * Desktop EditSliders groups for the basic panel, curves, HSL and colour grading
 * (EditSliders.jsx:692-1040). Not mounted until editRender matches the desktop.
 * Presets, the histogram, crop, masks, effects and detail stay with their own owners.
 */
export default function SliderPanel({ grade, onGrade, disabled = false, tool = '', onTool, onAutoWhiteBalance }) {
  const [open, setOpen] = useState(() => new Set(OPEN_AT_START));
  const source = grade || {};
  const sourceRef = useRef(source);
  const onGradeRef = useRef(onGrade);
  sourceRef.current = source;
  onGradeRef.current = onGrade;
  const curveChannel = source.curves?.channel || 'luma';

  const toggle = id =>
    setOpen(previous => {
      const next = new Set(previous);
      if (next.has(id)) next.delete(id);
      else next.add(id);
      return next;
    });

  const patch = next => {
    const merged = mergeGrade(sourceRef.current, next);
    onGradeRef.current(merged);
    return merged;
  };

  const pickTool = id => onTool?.(tool === id ? '' : id);

  const onCurvePoints = points => {
    const curves = sourceRef.current.curves || {};
    patch({ curves: { ...curves, channel: curveChannel, [curveChannel]: points } });
  };

  return (
    <ScrollView style={styles.scroll} contentContainerStyle={styles.content} nestedScrollEnabled>
      <WhiteBalanceGroup
        source={source}
        open={open.has('whiteBalance')}
        onToggle={() => toggle('whiteBalance')}
        patch={patch}
        disabled={disabled}
        tool={tool}
        onPickTool={pickTool}
        onAutoWhiteBalance={onAutoWhiteBalance}
      />
      <LightGroup
        source={source}
        open={open.has('light')}
        onToggle={() => toggle('light')}
        patch={patch}
        disabled={disabled}
      />
      <PresenceGroup
        source={source}
        open={open.has('presence')}
        onToggle={() => toggle('presence')}
        patch={patch}
        disabled={disabled}
      />
      <CurvesGroup
        source={source}
        open={open.has('curves')}
        onToggle={() => toggle('curves')}
        patch={patch}
        disabled={disabled}
        onCurvePoints={onCurvePoints}
      />
      <HslGroup
        source={source}
        open={open.has('hsl')}
        onToggle={() => toggle('hsl')}
        patch={patch}
        disabled={disabled}
        tool={tool}
        onPickTool={pickTool}
      />
      <GradingGroup
        source={source}
        open={open.has('grading')}
        onToggle={() => toggle('grading')}
        patch={patch}
        disabled={disabled}
        tool={tool}
        onPickTool={pickTool}
      />
    </ScrollView>
  );
}

const styles = StyleSheet.create({
  scroll: { flex: 1 },
  content: { paddingBottom: space.s24 },
});
