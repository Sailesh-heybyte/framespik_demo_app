import React, { useEffect, useState } from 'react';
import { StyleSheet } from 'react-native';
import Animated, { FadeInDown, FadeOut } from 'react-native-reanimated';
import AppText from '../../components/AppText';
import { useReceiverStore } from '../../store/useReceiverStore';
import { t } from '../../i18n';
import { colors, radius, space } from '../../styles/tokens';

const SHOW_MS = 6000;

// A file that broke off mid-way (camera left Wi-Fi). Shown for a few seconds; the camera resends.
export default function FailureNote() {
  const failure = useReceiverStore(state => state.lastFailure);
  const [visible, setVisible] = useState(null);

  useEffect(() => {
    if (!failure) {
      return undefined;
    }
    setVisible(failure);
    const timer = setTimeout(() => setVisible(null), SHOW_MS);
    return () => clearTimeout(timer);
  }, [failure]);

  if (!visible) {
    return null;
  }
  return (
    <Animated.View entering={FadeInDown} exiting={FadeOut} style={styles.note}>
      <AppText variant="small" tone="danger">
        {t('transferFailed', { name: visible.fileName, camera: visible.camera.toUpperCase() })}
      </AppText>
    </Animated.View>
  );
}

const styles = StyleSheet.create({
  note: { padding: space.s12, borderRadius: radius.md, backgroundColor: colors.dangerSubtle },
});
