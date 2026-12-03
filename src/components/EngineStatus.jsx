import React, { useEffect, useState } from 'react';
import { StyleSheet, View } from 'react-native';
import { Cpu } from 'lucide-react-native';
import AppText from './AppText';
import { getEngineInfo } from '../engine';
import { t } from '../i18n';
import { getErrorMessage } from '../utils/errors';
import { formatBytes } from '../utils/format';
import { colors, space } from '../styles/tokens';

// One line that proves the native engine answers (phase 0 health check).
export default function EngineStatus() {
  const [text, setText] = useState(t('engineChecking'));
  const [isOk, setIsOk] = useState(true);

  useEffect(() => {
    getEngineInfo()
      .then(info => setText(t('engineReady', { cores: info.cores, free: formatBytes(info.freeBytes) })))
      .catch(e => {
        setIsOk(false);
        setText(t('engineError', { message: getErrorMessage(e) }));
      });
  }, []);

  return (
    <View style={styles.row}>
      <Cpu size={16} strokeWidth={1.5} color={isOk ? colors.success : colors.danger} />
      <AppText variant="small" tone="secondary" style={styles.flex}>
        {t('engineTitle')} · {text}
      </AppText>
    </View>
  );
}

const styles = StyleSheet.create({
  row: { flexDirection: 'row', alignItems: 'center', gap: space.s8 },
  flex: { flex: 1 },
});
