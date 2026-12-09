import React, { useState } from 'react';
import { StyleSheet, View } from 'react-native';
import { Check, ChevronDown } from 'lucide-react-native';
import AppText from '../../../components/AppText';
import PressableScale from '../../../components/PressableScale';
import { colors, radius, space } from '../../../styles/tokens';

// Desktop SelectMenu (controls.jsx:151). Same option order, same onChange(id).
export default function EditSelect({ label, value, options, onChange }) {
  const [open, setOpen] = useState(false);
  const current = options.find(row => row.id === value);
  return (
    <View style={styles.holder}>
      <PressableScale
        onPress={() => setOpen(on => !on)}
        accessibilityRole="button"
        accessibilityLabel={label}
        accessibilityState={{ expanded: open }}
        style={styles.button}
      >
        <AppText variant="small" numberOfLines={1} style={styles.value}>
          {current ? current.label : ''}
        </AppText>
        <ChevronDown size={16} strokeWidth={1.5} color={colors.textSecondary} />
      </PressableScale>
      {open ? (
        <View style={styles.menu} accessibilityRole="list">
          {options.map(row => {
            const selected = row.id === value;
            return (
              <PressableScale
                key={row.id}
                accessibilityRole="button"
                accessibilityLabel={row.label}
                accessibilityState={{ selected }}
                onPress={() => {
                  onChange(row.id);
                  setOpen(false);
                }}
                style={[styles.item, selected && styles.itemOn]}
              >
                <AppText variant="body" style={styles.itemLabel}>
                  {row.label}
                </AppText>
                {selected ? <Check size={16} strokeWidth={1.5} color={colors.textPrimary} /> : null}
              </PressableScale>
            );
          })}
        </View>
      ) : null}
    </View>
  );
}

const styles = StyleSheet.create({
  holder: { width: 148 },
  button: {
    flexDirection: 'row',
    alignItems: 'center',
    gap: space.s4,
    paddingVertical: space.s8,
    paddingHorizontal: space.s8,
    borderRadius: radius.sm,
    borderWidth: 1,
    borderColor: colors.borderDefault,
    backgroundColor: colors.bgSurface,
  },
  value: { flex: 1 },
  menu: {
    marginTop: space.s4,
    borderRadius: radius.sm,
    borderWidth: 1,
    borderColor: colors.borderDefault,
    backgroundColor: colors.bgSurface,
    overflow: 'hidden',
  },
  item: {
    flexDirection: 'row',
    alignItems: 'center',
    gap: space.s8,
    paddingVertical: space.s8,
    paddingHorizontal: space.s12,
  },
  itemOn: { backgroundColor: colors.bgSubtle },
  itemLabel: { flex: 1 },
});
