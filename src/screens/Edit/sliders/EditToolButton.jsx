import React from 'react';
import { StyleSheet } from 'react-native';
import PressableScale from '../../../components/PressableScale';
import { colors, radius } from '../../../styles/tokens';

// The square tool in a group head: eye, reset, dropper, target (photoCulling.scss .cullEditTool).
export default function EditToolButton({ label, active = false, disabled = false, onPress, Icon }) {
  const ink = active ? colors.textInverse : colors.textSecondary;
  return (
    <PressableScale
      onPress={onPress}
      disabled={disabled}
      accessibilityRole="button"
      accessibilityLabel={label}
      accessibilityState={{ disabled, selected: active }}
      style={[styles.button, active && styles.active, disabled && styles.off]}
    >
      <Icon size={20} strokeWidth={1.5} color={ink} />
    </PressableScale>
  );
}

const styles = StyleSheet.create({
  button: {
    width: 40,
    height: 40,
    borderRadius: radius.sm,
    alignItems: 'center',
    justifyContent: 'center',
  },
  active: { backgroundColor: colors.bgInverse },
  off: { opacity: 0.4 },
});
