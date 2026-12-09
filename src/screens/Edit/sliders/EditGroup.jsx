import React from 'react';
import { StyleSheet, View } from 'react-native';
import { ChevronDown, Eye, EyeOff, RotateCcw } from 'lucide-react-native';
import AppText from '../../../components/AppText';
import PressableScale from '../../../components/PressableScale';
import { colors, space } from '../../../styles/tokens';
import EditToolButton from './EditToolButton';

// One collapsible edit group. Eye and reset match EditSliderControls.jsx Group (194-262).
export default function EditGroup({
  title,
  Icon,
  open,
  onToggle,
  enabled,
  onEnabled,
  onReset,
  disabled = false,
  aside = null,
  children,
}) {
  return (
    <View style={styles.group}>
      <View style={[styles.head, open && styles.headOpen]}>
        <PressableScale
          onPress={onToggle}
          accessibilityRole="button"
          accessibilityLabel={title}
          accessibilityState={{ expanded: open }}
          style={styles.toggle}
        >
          <View style={open ? styles.chevronOpen : styles.chevronClosed}>
            <ChevronDown size={22} strokeWidth={1.5} color={colors.textSecondary} />
          </View>
          {Icon ? <Icon size={16} strokeWidth={1.5} color={colors.textTertiary} /> : null}
          <AppText variant="title" style={styles.title}>
            {title}
          </AppText>
        </PressableScale>
        <View style={styles.tools}>
          <EditToolButton
            label={enabled ? `Hide ${title}` : `Show ${title}`}
            disabled={disabled}
            onPress={onEnabled}
            Icon={enabled ? Eye : EyeOff}
          />
          <EditToolButton label={`Reset ${title}`} disabled={disabled} onPress={onReset} Icon={RotateCcw} />
        </View>
        {aside}
      </View>
      {open ? <View style={enabled === false ? styles.muted : null}>{children}</View> : null}
    </View>
  );
}

const styles = StyleSheet.create({
  group: {
    paddingVertical: space.s12,
    borderBottomWidth: 1,
    borderBottomColor: colors.borderSubtle,
  },
  head: { flexDirection: 'row', alignItems: 'center', gap: space.s8 },
  headOpen: { marginBottom: space.s8 },
  toggle: { flex: 1, flexDirection: 'row', alignItems: 'center', gap: space.s8, minWidth: 0 },
  title: { flexShrink: 1 },
  tools: { flexDirection: 'row', alignItems: 'center' },
  chevronOpen: { transform: [{ rotate: '0deg' }] },
  chevronClosed: { transform: [{ rotate: '-90deg' }] },
  muted: { opacity: 0.45 },
});
