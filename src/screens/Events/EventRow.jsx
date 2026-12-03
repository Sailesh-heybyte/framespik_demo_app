import React from 'react';
import { StyleSheet, View } from 'react-native';
import Animated, { FadeInDown } from 'react-native-reanimated';
import { CalendarHeart, ChevronRight } from 'lucide-react-native';
import AppText from '../../components/AppText';
import PressableScale from '../../components/PressableScale';
import { t } from '../../i18n';
import { formatDate } from '../../utils/format';
import { colors, radius, space } from '../../styles/tokens';

export default function EventRow({ event, index, onPress }) {
  return (
    <Animated.View entering={FadeInDown.delay(index * 50).duration(320)}>
      <PressableScale onPress={onPress} style={styles.row} accessibilityRole="button">
        <View style={styles.icon}>
          <CalendarHeart size={20} strokeWidth={1.5} color={colors.accent} />
        </View>
        <View style={styles.texts}>
          <AppText variant="title" numberOfLines={1}>
            {event.name}
          </AppText>
          <AppText variant="small" tone="secondary">
            {t('eventCreatedOn', { date: formatDate(event.createdAt) })} ·{' '}
            {event.photoCount ? t('eventPhotos', { count: event.photoCount }) : t('eventPhotosNone')}
          </AppText>
        </View>
        <ChevronRight size={20} strokeWidth={1.5} color={colors.textTertiary} />
      </PressableScale>
    </Animated.View>
  );
}

const styles = StyleSheet.create({
  row: {
    flexDirection: 'row',
    alignItems: 'center',
    gap: space.s12,
    padding: space.s12,
    borderRadius: radius.md,
    backgroundColor: colors.bgSurface,
  },
  icon: {
    width: 44,
    aspectRatio: 1,
    borderRadius: radius.md,
    alignItems: 'center',
    justifyContent: 'center',
    backgroundColor: colors.accentSubtle,
  },
  texts: { flex: 1, gap: space.s2 },
});
