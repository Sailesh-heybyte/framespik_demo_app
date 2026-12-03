import React from 'react';
import { StyleSheet } from 'react-native';
import Animated, { FadeIn } from 'react-native-reanimated';
import AppText from '../../components/AppText';
import PulseDot from '../../components/PulseDot';
import { useReceiverStore } from '../../store/useReceiverStore';
import { t } from '../../i18n';
import { colors, space } from '../../styles/tokens';

// Shown while there are no photos: a calm pulse when receiving, plain text when off.
export default function WaitingState() {
  const isOn = useReceiverStore(state => state.status === 'on');
  return (
    <Animated.View entering={FadeIn.duration(400)} style={styles.box}>
      <PulseDot color={isOn ? colors.accent : colors.borderStrong} size={14} isActive={isOn} />
      <AppText variant="title">{isOn ? t('waitingTitle') : t('offTitle')}</AppText>
      <AppText variant="body" tone="secondary" style={styles.text}>
        {isOn ? t('waitingText') : t('offText')}
      </AppText>
    </Animated.View>
  );
}

const styles = StyleSheet.create({
  box: { alignItems: 'center', gap: space.s8, paddingVertical: space.s40 },
  text: { textAlign: 'center', paddingHorizontal: space.s24 },
});

