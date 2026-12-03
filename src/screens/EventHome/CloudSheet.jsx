import React, { useEffect, useState } from 'react';
import AppText from '../../components/AppText';
import BottomSheet from '../../components/BottomSheet';
import Button from '../../components/Button';
import TextField from '../../components/TextField';
import { cancelUpload } from '../../engine';
import { useReceiverStore } from '../../store/useReceiverStore';
import { DEFAULT_CLOUD_URL } from '../../config/cloud';
import { t } from '../../i18n';

// Where the upload goes: the live Framespik Cloud (Vercel), or DemoCloud on the PC for tests.
// Saving a new address stops an upload that is running, so it can start again at the new one.
export default function CloudSheet({ isOpen, onClose }) {
  const cloudUrl = useReceiverStore(state => state.upload.cloudUrl);
  const [value, setValue] = useState(cloudUrl || DEFAULT_CLOUD_URL);

  useEffect(() => {
    if (isOpen) {
      setValue(cloudUrl || DEFAULT_CLOUD_URL);
    }
  }, [isOpen, cloudUrl]);

  const save = url => {
    const state = useReceiverStore.getState();
    const isRunning = ['connecting', 'uploading', 'waitingScan'].includes(state.upload.state);
    if (isRunning) {
      cancelUpload();
    }
    state.setUpload({ ...state.upload, state: isRunning ? 'cancelled' : state.upload.state, cloudUrl: url.trim() });
    onClose();
  };

  return (
    <BottomSheet isOpen={isOpen} onClose={onClose} title={t('cloudSheetTitle')}>
      <AppText variant="body" tone="secondary">
        {t('cloudSheetText')}
      </AppText>
      <TextField
        label={t('cloudSheetLabel')}
        value={value}
        onChangeText={setValue}
        autoCapitalize="none"
        autoCorrect={false}
        keyboardType="url"
        placeholder="https://…vercel.app"
      />
      <Button title={t('cloudSheetSave')} onPress={() => save(value)} />
      {DEFAULT_CLOUD_URL ? (
        <Button title={t('cloudSheetReset')} look="ghost" size="sm" onPress={() => save(DEFAULT_CLOUD_URL)} />
      ) : null}
    </BottomSheet>
  );
}
