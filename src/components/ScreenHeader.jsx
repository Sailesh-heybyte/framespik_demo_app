import React from 'react';
import { StyleSheet, View } from 'react-native';
import { ArrowLeft } from 'lucide-react-native';
import AppText from './AppText';
import PressableScale from './PressableScale';
import { colors, radius, space } from '../styles/tokens';

export default function ScreenHeader({ title, subtitle, onBack }) {
  return (
    <View style={styles.row}>
      {onBack ? (
        <PressableScale onPress={onBack} style={styles.back} accessibilityRole="button" accessibilityLabel="Back">
          <ArrowLeft size={20} strokeWidth={1.5} color={colors.textPrimary} />
        </PressableScale>
      ) : null}
      <View style={styles.texts}>
        <AppText variant="heading" numberOfLines={1}>
          {title}
        </AppText>
        {subtitle ? (
          <AppText variant="small" tone="secondary" numberOfLines={1}>
            {subtitle}
          </AppText>
        ) : null}
      </View>
    </View>
  );
}

const styles = StyleSheet.create({
  row: { flexDirection: 'row', alignItems: 'center', gap: space.s12, paddingVertical: space.s12 },
  back: {
    width: 40,
    aspectRatio: 1,
    borderRadius: radius.full,
    alignItems: 'center',
    justifyContent: 'center',
    backgroundColor: colors.bgSubtle,
  },
  texts: { flex: 1 },
});
