import React from 'react';
import { ScrollView, StyleSheet, View } from 'react-native';
import { Minus, Plus } from 'lucide-react-native';
import AppText from '../../components/AppText';
import BottomSheet from '../../components/BottomSheet';
import Button from '../../components/Button';
import PressableScale from '../../components/PressableScale';
import Chip from './Chip';
import StopRow from './StopRow';
import SwitchRow from './SwitchRow';
import {
  SELECTION_STOPS,
  SHOOT_TYPES,
  STRICTNESS_STOPS,
  TARGET_MAX,
  TARGET_MIN,
  clampTarget,
  closedEyesExpected,
  eyesChecked,
  resolveShootType,
  targetCountFor,
} from '../../cull/desktopRules';
import { t } from '../../i18n';
import { colors, radius, space } from '../../styles/tokens';

const TARGET_STEP = 5;

/*
 * The desktop's cull settings (CullPrefsPopup): shoot category, Auto Selection or Cull to Target,
 * closed eyes, blurry photos, duplicates and highlights. Each change is the desktop's own.
 */
export default function PlanSheet({ isOpen, plan, total, isRunning, onChange, onRun, onClose }) {
  const shootId = resolveShootType(plan.shootType);
  const currentShoot = SHOOT_TYPES.find(item => item.id === shootId);
  const percent = clampTarget(plan.targetPercent);

  const setShoot = id =>
    onChange(id === shootId ? plan : { ...plan, shootType: id, eyesChoice: '', detectEyes: undefined });
  const setStrength = id => {
    const level = SELECTION_STOPS.find(stop => stop.id === id)?.level || 'M';
    onChange({ ...plan, strength: id, duplicates: level, blinks: level });
  };
  const selectionStops = SELECTION_STOPS.map(stop => {
    if (stop.id !== 'few') {
      return stop;
    }
    const setLine = currentShoot ? `A tight ${currentShoot.label} set.` : 'A tight set for the category you pick above.';
    return { ...stop, hint: `Keeps the strong photos from each group. ${setLine}` };
  });
  const stepTarget = delta => onChange({ ...plan, targetPercent: clampTarget(percent + delta) });

  return (
    <BottomSheet isOpen={isOpen} onClose={onClose} title={t('cullPlanTitle')}>
      <ScrollView style={styles.scroll} contentContainerStyle={styles.body} showsVerticalScrollIndicator={false}>
        <View style={styles.block}>
          <AppText variant="label">{t('cullShootType')}</AppText>
          <View style={styles.wrap}>
            {SHOOT_TYPES.map(type => (
              <Chip key={type.id} label={type.label} isOn={type.id === shootId} onPress={() => setShoot(type.id)} />
            ))}
          </View>
        </View>

        <View style={styles.wrap}>
          <Chip label={t('cullAutoSelection')} isOn={plan.mode !== 'target'} onPress={() => onChange({ ...plan, mode: 'auto' })} />
          <Chip label={t('cullToTarget')} isOn={plan.mode === 'target'} onPress={() => onChange({ ...plan, mode: 'target' })} />
        </View>

        {plan.mode === 'target' ? (
          <View style={styles.block}>
            <AppText variant="label">{t('cullTargetKeep')}</AppText>
            <View style={styles.stepper}>
              <PressableScale style={styles.stepBtn} onPress={() => stepTarget(-TARGET_STEP)} disabled={percent <= TARGET_MIN}>
                <Minus size={16} strokeWidth={2} color={colors.textPrimary} />
              </PressableScale>
              <AppText variant="title">{t('cullTargetValue', { percent, count: targetCountFor(percent, total) })}</AppText>
              <PressableScale style={styles.stepBtn} onPress={() => stepTarget(TARGET_STEP)} disabled={percent >= TARGET_MAX}>
                <Plus size={16} strokeWidth={2} color={colors.textPrimary} />
              </PressableScale>
            </View>
          </View>
        ) : (
          <StopRow
            title={t('cullAutoSelection')}
            stops={selectionStops}
            value={SELECTION_STOPS.some(stop => stop.id === plan.strength) ? plan.strength : 'standard'}
            onPick={setStrength}
          />
        )}

        <SwitchRow
          label={t('cullClosedEyes')}
          note={closedEyesExpected(plan.shootType) ? t('cullClosedEyesExpected') : t('cullClosedEyesNote')}
          isOn={eyesChecked(plan)}
          onChange={on => onChange({ ...plan, eyesChoice: on ? 'on' : 'off', detectEyes: on })}
        />
        <SwitchRow
          label={t('cullBlurry')}
          isOn={plan.detectBlur !== false}
          onChange={on => onChange({ ...plan, detectBlur: on })}
        />
        {plan.detectBlur !== false ? (
          <StopRow
            title={t('cullBlurLevel')}
            stops={STRICTNESS_STOPS}
            value={plan.focus}
            onPick={id => onChange({ ...plan, focus: id })}
          />
        ) : null}
        <SwitchRow
          label={t('cullDuplicates')}
          note={t('cullDuplicatesNote')}
          isOn={plan.detectDuplicates !== false}
          onChange={on => onChange({ ...plan, detectDuplicates: on })}
        />
        <SwitchRow
          label={t('cullHighlights')}
          note={t('cullHighlightsNote')}
          isOn={plan.detectHighlights === true}
          onChange={on => onChange({ ...plan, detectHighlights: on })}
        />
      </ScrollView>
      <Button
        title={shootId ? t('cullStart') : t('cullPickShoot')}
        look="accent"
        disabled={!shootId || isRunning || !total}
        onPress={onRun}
      />
    </BottomSheet>
  );
}

const styles = StyleSheet.create({
  scroll: { maxHeight: 520 },
  body: { gap: space.s20, paddingBottom: space.s8 },
  block: { gap: space.s8 },
  wrap: { flexDirection: 'row', flexWrap: 'wrap', gap: space.s8 },
  stepper: { flexDirection: 'row', alignItems: 'center', gap: space.s16 },
  stepBtn: {
    width: 36,
    height: 36,
    borderRadius: radius.full,
    borderWidth: 1,
    borderColor: colors.borderDefault,
    alignItems: 'center',
    justifyContent: 'center',
  },
});
