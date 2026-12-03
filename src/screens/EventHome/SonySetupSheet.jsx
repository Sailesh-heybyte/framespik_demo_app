import React from 'react';
import { ScrollView, StyleSheet } from 'react-native';
import AppText from '../../components/AppText';
import BottomSheet from '../../components/BottomSheet';
import Button from '../../components/Button';
import SetupStep from './SetupStep';
import { useReceiverStore } from '../../store/useReceiverStore';
import { t } from '../../i18n';
import { space } from '../../styles/tokens';

// The α7 IV menu steps, with this phone's real values filled in.
export default function SonySetupSheet({ isOpen, onClose }) {
  const info = useReceiverStore(state => state.info);
  const values = {
    ip: info?.addresses?.[0]?.ip || '—',
    port: info?.port || 2121,
    user: 'cam1',
    password: info?.password || '—',
  };
  const steps = [1, 2, 3, 4, 5, 6];

  return (
    <BottomSheet isOpen={isOpen} onClose={onClose} title={t('setupTitle')}>
      <ScrollView style={styles.scroll} contentContainerStyle={styles.content}>
        <AppText variant="small" tone="secondary">
          {t('setupIntro')}
        </AppText>
        {steps.map(number => (
          <SetupStep
            key={number}
            number={number}
            title={t(`setupStep${number}Title`)}
            text={t(`setupStep${number}Text`, values)}
          />
        ))}
      </ScrollView>
      <Button title={t('setupDone')} onPress={onClose} />
    </BottomSheet>
  );
}

const styles = StyleSheet.create({
  scroll: { maxHeight: 420 },
  content: { gap: space.s16 },
});
