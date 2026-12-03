import React from 'react';
import { StyleSheet, View } from 'react-native';
import AppText from '../../components/AppText';
import Card from '../../components/Card';
import CameraChip from './CameraChip';
import { useReceiverStore } from '../../store/useReceiverStore';
import { t } from '../../i18n';
import { space } from '../../styles/tokens';

export default function CameraList() {
  const cameras = useReceiverStore(state => state.cameras);
  const incoming = useReceiverStore(state => state.incoming);
  const users = Object.keys(cameras).sort();

  if (!users.length) {
    return null;
  }

  // The newest file each camera is still sending.
  const sending = {};
  Object.values(incoming).forEach(item => {
    sending[item.camera] = item;
  });

  return (
    <Card>
      <AppText variant="caption" tone="secondary">
        {t('camerasTitle').toUpperCase()}
      </AppText>
      <View style={styles.list}>
        {users.map(user => (
          <CameraChip key={user} camera={cameras[user]} incoming={sending[user]} />
        ))}
      </View>
    </Card>
  );
}

const styles = StyleSheet.create({ list: { gap: space.s8 } });
