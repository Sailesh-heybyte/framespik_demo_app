import React, { useState } from 'react';
import { StyleSheet, View } from 'react-native';
import BottomSheet from '../../components/BottomSheet';
import Button from '../../components/Button';
import TextField from '../../components/TextField';
import { useEventsStore } from '../../store/useEventsStore';
import { t } from '../../i18n';
import { space } from '../../styles/tokens';

export default function CreateEventSheet({ isOpen, onClose, onCreated }) {
  const createDemoEvent = useEventsStore(state => state.createDemoEvent);
  const [name, setName] = useState(t('eventNameDefault'));
  const [isSaving, setIsSaving] = useState(false);

  async function handleCreate() {
    setIsSaving(true);
    const event = await createDemoEvent(name || t('eventNameDefault'));
    setIsSaving(false);
    onCreated(event);
  }

  return (
    <BottomSheet isOpen={isOpen} onClose={onClose} title={t('newEventTitle')}>
      <TextField label={t('eventNameLabel')} value={name} onChangeText={setName} maxLength={60} autoFocus />
      <View style={styles.actions}>
        <Button title={t('cancel')} look="secondary" onPress={onClose} style={styles.flex} />
        <Button title={t('createEvent')} onPress={handleCreate} isLoading={isSaving} style={styles.flex} />
      </View>
    </BottomSheet>
  );
}

const styles = StyleSheet.create({
  actions: { flexDirection: 'row', gap: space.s12 },
  flex: { flex: 1 },
});
