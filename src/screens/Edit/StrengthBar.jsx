import React from 'react';
import { StyleSheet, View } from 'react-native';
import AppText from '../../components/AppText';
import PressableScale from '../../components/PressableScale';
import { COLOR_STRENGTHS } from '../../edit/desktopEditRules';
import { t } from '../../i18n';
import { colors, radius, space } from '../../styles/tokens';

/*
 * ColorStep's strength. PhotoCulling stores the id ('H', 'M', or 'L', default 'M')
 * and passes it as ColorStep's strength prop. The preview and batch correct send
 * colorEngineStrength(id) ('high', 'medium', 'low'), not the letter.
 * An id this list does not contain is Medium, the same fallback as the After badge.
 * This is not the grade's 0-100 strength. The edit column never shows a slider for that.
 */
function selectedId(strength) {
  return strength === 'H' || strength === 'L' ? strength : 'M';
}

export default function StrengthBar({ strength, disabled = false, onChange }) {
  const selected = selectedId(strength);
  const current = COLOR_STRENGTHS.find(row => row.id === selected) || COLOR_STRENGTHS.find(row => row.id === 'M');
  return (
    <View style={styles.root}>
      <AppText variant="label">{t('editStrength')}</AppText>
      <View
        style={[styles.bar, disabled && styles.off]}
        accessibilityRole="radiogroup"
        accessibilityLabel={t('editStrength')}
      >
        {COLOR_STRENGTHS.map(row => {
          const on = row.id === selected;
          return (
            <PressableScale
              key={row.id}
              disabled={disabled}
              onPress={() => {
                if (typeof onChange === 'function') onChange(row.id);
              }}
              accessibilityRole="radio"
              accessibilityState={{ selected: on, disabled }}
              accessibilityLabel={row.label}
              accessibilityHint={row.note}
              style={[styles.stop, on && styles.stopOn]}
            >
              <AppText variant="caption" tone={on ? 'inverse' : 'secondary'}>
                {row.label}
              </AppText>
            </PressableScale>
          );
        })}
      </View>
      {current?.note ? (
        <AppText variant="small" tone="secondary">
          {current.note}
        </AppText>
      ) : null}
    </View>
  );
}

const styles = StyleSheet.create({
  root: { gap: space.s8 },
  bar: {
    flexDirection: 'row',
    borderRadius: radius.full,
    borderWidth: 1,
    borderColor: colors.borderDefault,
    backgroundColor: colors.bgSurface,
    overflow: 'hidden',
  },
  stop: { flex: 1, alignItems: 'center', paddingVertical: space.s8 },
  stopOn: { backgroundColor: colors.bgInverse },
  off: { opacity: 0.4 },
});
