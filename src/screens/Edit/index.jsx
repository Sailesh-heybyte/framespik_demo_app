import React, { useCallback, useEffect, useState } from 'react';
import { StyleSheet, View } from 'react-native';
import { SafeAreaView } from 'react-native-safe-area-context';
import AppText from '../../components/AppText';
import ScreenHeader from '../../components/ScreenHeader';
import { importEditPreset, listEditPresets, setEditPanel } from '../../engine';
import { useEditUpload } from '../../hooks/useEditUpload';
import { EDIT_ENABLED } from '../../i18n/en.edit';
import { t } from '../../i18n';
import { useCullStore } from '../../store/useCullStore';
import { useReceiverStore } from '../../store/useReceiverStore';
import { colors, radius, space } from '../../styles/tokens';
import AutoButton from './AutoButton';
import BeforeAfter from './BeforeAfter';
import PresetList from './PresetList';
import SliderPanel from './SliderPanel';
import StrengthBar from './StrengthBar';

const PAD = space.s20;
const EMPTY_GRADE = { strength: 100, whiteBalance: 'custom', profile: 'color' };

/*
 * editRender is not the desktop's grade yet. EDIT_ENABLED stays false, so this screen
 * shows the unavailable notice. The desktop column is mounted only after that flag is on.
 */
export default function Edit({ navigation }) {
  if (!EDIT_ENABLED) {
    return <Unavailable navigation={navigation} />;
  }
  return <EditWorkspace navigation={navigation} />;
}

function Unavailable({ navigation }) {
  return (
    <SafeAreaView style={styles.safe} edges={['top', 'left', 'right']}>
      <View style={styles.headerPad}>
        <ScreenHeader title={t('editTitle')} subtitle={t('editSubtitle')} onBack={() => navigation.goBack()} />
      </View>
      <View style={styles.body}>
        <View style={styles.note}>
          <AppText variant="bodyStrong">{t('editUnavailableTitle')}</AppText>
          <AppText variant="body" tone="secondary">
            {t('editUnavailable')}
          </AppText>
        </View>
      </View>
    </SafeAreaView>
  );
}

function EditWorkspace({ navigation }) {
  const photoOrder = useReceiverStore(state => state.photoOrder);
  const photos = useReceiverStore(state => state.photos);
  const strength = useCullStore(state => state.edit.strength);
  const [photoId, setPhotoId] = useState('');
  const [grade, setGrade] = useState(() => ({ ...EMPTY_GRADE }));
  const [presets, setPresets] = useState([]);
  const [tool, setTool] = useState('');
  const [note, setNote] = useState('');
  const upload = useEditUpload({ enabled: EDIT_ENABLED });
  const photo = photoId ? photos[photoId] : null;
  const photoPath = photo?.jpegPath || photo?.rawPath || '';

  useEffect(() => {
    if (photoId && photos[photoId]) return;
    setPhotoId(photoOrder[0] || '');
  }, [photoId, photoOrder, photos]);

  useEffect(() => {
    setGrade({ ...EMPTY_GRADE });
    setTool('');
  }, [photoId]);

  useEffect(() => {
    let live = true;
    listEditPresets()
      .then(rows => {
        if (live) setPresets(Array.isArray(rows) ? rows : []);
      })
      .catch(error => {
        if (live) setNote(error?.message || '');
      });
    return () => {
      live = false;
    };
  }, []);

  const onGrade = useCallback(
    next => {
      setGrade(next);
      if (!photoId) return;
      setEditPanel(photoId, next).catch(error => setNote(error?.message || ''));
    },
    [photoId],
  );

  const onImport = useCallback(async () => importEditPreset(), []);

  const onRefresh = useCallback(async () => {
    const rows = await listEditPresets();
    setPresets(Array.isArray(rows) ? rows : []);
  }, []);

  return (
    <SafeAreaView style={styles.safe} edges={['top', 'left', 'right']}>
      <View style={styles.headerPad}>
        <ScreenHeader title={t('editTitle')} subtitle={t('editSubtitle')} onBack={() => navigation.goBack()} />
      </View>
      <View style={styles.body}>
        {photoId ? null : (
          <AppText variant="body" tone="secondary">
            {t('editNoPhotos')}
          </AppText>
        )}
        <BeforeAfter enabled={EDIT_ENABLED} photoId={photoId} grade={grade} strengthId={strength} />
        <StrengthBar
          strength={strength}
          disabled={!photoId}
          onChange={id => useCullStore.getState().setEdit({ strength: id })}
        />
        <AutoButton enabled={EDIT_ENABLED} photoId={photoId} />
        <PresetList
          grade={grade}
          onGrade={onGrade}
          presets={presets}
          disabled={!photoId}
          photoPath={photoPath}
          onImport={onImport}
          onRefresh={onRefresh}
        />
      </View>
      <View style={styles.panel}>
        <SliderPanel grade={grade} onGrade={onGrade} disabled={!photoId} tool={tool} onTool={setTool} />
      </View>
      <View style={styles.footer}>
        <AppText variant="small" tone="secondary">
          {upload.ready.length ? t('editUploadUnwired') : upload.summary}
        </AppText>
        {note ? (
          <AppText variant="small" tone="secondary">
            {note}
          </AppText>
        ) : null}
      </View>
    </SafeAreaView>
  );
}

const styles = StyleSheet.create({
  safe: { flex: 1, backgroundColor: colors.bgApp },
  headerPad: { paddingHorizontal: PAD },
  body: { padding: PAD, gap: space.s16 },
  note: {
    gap: space.s8,
    padding: space.s16,
    borderRadius: radius.md,
    backgroundColor: colors.bgSubtle,
  },
  panel: { flex: 1 },
  footer: { paddingHorizontal: PAD, paddingBottom: space.s16, gap: space.s8 },
});
