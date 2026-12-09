import React, { useState } from 'react';
import { StyleSheet, View } from 'react-native';
import { Sparkles } from 'lucide-react-native';
import AppText from '../../components/AppText';
import Button from '../../components/Button';
import PressableScale from '../../components/PressableScale';
import ProgressBar from '../../components/ProgressBar';
import { COLOR_STRENGTH } from '../../cull/constants';
import { useCullRows } from '../../cull/useCullRows';
import { setEditPanel, startAutoEdit } from '../../engine';
import { EDIT_ENABLED, editT } from '../../i18n/en.edit';
import { t } from '../../i18n';
import { useCullStore } from '../../store/useCullStore';
import { useReceiverStore } from '../../store/useReceiverStore';
import { colors, radius, space } from '../../styles/tokens';

/*
 * Desktop Colour step Auto (ColorStep.jsx). One photo calls the same door as
 * autoEditSettings: the Natural look. Auto all calls the same door as startAutoEvent
 * for the photos on screen (keepers after a cull, otherwise every received photo).
 * Strength is the desktop COLOR_STRENGTHS word the phone engine reads (high / medium / low).
 * B&W and Stop are on screen. The engine door does not send a style and has no cancel,
 * so those two presses do not start a second, different edit.
 */

const ENGINE = { H: 'high', M: 'medium', L: 'low', high: 'high', medium: 'medium', low: 'low' };
const STRENGTH_NOTE = { H: 'editStrengthHighNote', M: 'editStrengthMediumNote', L: 'editStrengthLowNote' };
const CLEAN_GRADE = { strength: 100, whiteBalance: 'custom', profile: 'color' };

function strengthIdOf(value) {
  if (value === 'H' || value === 'high') {
    return 'H';
  }
  if (value === 'L' || value === 'low') {
    return 'L';
  }
  return 'M';
}

function sourcePath(photo, row) {
  if (photo?.jpegPath) {
    return photo.jpegPath;
  }
  if (photo?.rawPath) {
    return photo.rawPath;
  }
  return row?.path || '';
}

// One file per photo: the jpeg the engine edits, or the raw when that is all that arrived.
function pathsFor(rows, photos) {
  const out = [];
  const seen = new Set();
  (rows || []).forEach(row => {
    const photo = photos[row.photoId] || photos[row.id] || null;
    const path = sourcePath(photo, row);
    if (!path || seen.has(path)) {
      return;
    }
    seen.add(path);
    out.push({ photoId: photo?.id || row.photoId || row.id || '', path });
  });
  return out;
}

export default function AutoButton({ enabled = EDIT_ENABLED, photoId = '' }) {
  const photos = useReceiverStore(state => state.photos);
  const photoOrder = useReceiverStore(state => state.photoOrder);
  const edit = useCullStore(state => state.edit);
  const cullStatus = useCullStore(state => state.session.status);
  const { keepers } = useCullRows();
  const [note, setNote] = useState('');
  const [styled, setStyled] = useState({});

  const cullDone = cullStatus === 'done';
  const asked = edit.scope === 'all' ? 'all' : 'keepers';
  const scope = asked === 'keepers' && cullDone && keepers.length ? 'keepers' : 'all';
  const strength = strengthIdOf(edit.strength);
  const list =
    scope === 'keepers'
      ? pathsFor(keepers, photos)
      : pathsFor(
          photoOrder.map(id => ({ id, photoId: id })),
          photos,
        );
  const focus = (photoId && pathsFor([{ id: photoId, photoId }], photos)[0]) || list[0] || null;
  const running = edit.status === 'running';
  const look = focus ? styled[focus.photoId] : '';

  if (!enabled) {
    return (
      <View style={styles.note}>
        <AppText variant="bodyStrong">{t('editUnavailableTitle')}</AppText>
        <AppText variant="body" tone="secondary">
          {t('editUnavailable')}
        </AppText>
      </View>
    );
  }

  const chooseScope = next => {
    const resolved = next === 'keepers' && keepers.length ? 'keepers' : 'all';
    useCullStore.getState().setEdit({ scope: resolved });
  };

  const run = async (style, targets) => {
    if (!enabled || running || !targets.length) {
      return;
    }
    if (style === 'bw') {
      setNote(editT('editAutoStyleUnwired'));
      return;
    }
    setNote('');
    const result = await startAutoEdit(ENGINE[strength] || 'medium', scope, targets.map(item => item.path));
    if (result?.status === 'done' && targets.length === 1 && targets[0].photoId) {
      setStyled(current => ({ ...current, [targets[0].photoId]: 'natural' }));
    }
  };

  const resetGrade = async () => {
    if (!focus || running) {
      return;
    }
    setStyled(current => ({ ...current, [focus.photoId]: '' }));
    try {
      await setEditPanel(focus.photoId, CLEAN_GRADE);
      setNote('');
    } catch (error) {
      setNote(error?.message || t('errorGeneric'));
    }
  };

  let eventTitle = editT('editAutoAll', { count: list.length });
  if (running) {
    eventTitle = edit.processed ? editT('editAutoOf', { done: edit.processed, total: edit.total }) : editT('editAutoReadingEvent');
  } else if ((edit.status === 'cancelled' || edit.status === 'error') && edit.processed > 0 && edit.total > edit.processed) {
    // Desktop Continue resumes the saved event job. This door sends the list again.
    eventTitle = t('editRunAgain');
  } else if (edit.status === 'done') {
    eventTitle = edit.kept
      ? editT('editAutoDoneKept', { edited: edit.processed, kept: edit.kept })
      : editT('editAutoDone', { edited: edit.processed });
  }

  return (
    <View style={styles.wrap}>
      <AppText variant="small" tone="secondary">
        {t('editStrength')}
      </AppText>
      <View style={styles.row}>
        {COLOR_STRENGTH.map(row => {
          const on = strength === row.id;
          return (
            <PressableScale
              key={row.id}
              onPress={() => useCullStore.getState().setEdit({ strength: row.id })}
              disabled={running}
              style={[styles.choice, on && styles.choiceOn]}
              accessibilityRole="button"
              accessibilityState={{ selected: on, disabled: running }}
            >
              <AppText variant="caption" tone={on ? 'primary' : 'secondary'}>
                {t(row.labelKey)}
              </AppText>
            </PressableScale>
          );
        })}
      </View>
      <AppText variant="small" tone="secondary">
        {editT(STRENGTH_NOTE[strength])}
      </AppText>

      <AppText variant="small" tone="secondary">
        {editT('editScopePhotos')}
      </AppText>
      <View style={styles.row}>
        <PressableScale
          onPress={() => chooseScope('keepers')}
          disabled={!cullDone || running}
          style={[styles.choice, scope === 'keepers' && styles.choiceOn, (!cullDone || running) && styles.off]}
          accessibilityRole="radio"
          accessibilityState={{ selected: scope === 'keepers', disabled: !cullDone || running }}
        >
          <AppText variant="caption">{editT('editCullKeepers')}</AppText>
        </PressableScale>
        <PressableScale
          onPress={() => chooseScope('all')}
          disabled={running}
          style={[styles.choice, scope === 'all' && styles.choiceOn]}
          accessibilityRole="radio"
          accessibilityState={{ selected: scope === 'all', disabled: running }}
        >
          <AppText variant="caption">{editT('editAllPhotos')}</AppText>
        </PressableScale>
      </View>
      {scope === 'keepers' && !list.length ? (
        <AppText variant="small" tone="secondary">
          {cullDone ? editT('editNoKeepers') : editT('editRunCullFirst')}
        </AppText>
      ) : null}
      {scope === 'all' && !list.length ? (
        <AppText variant="small" tone="secondary">
          {editT('editNoPhotos')}
        </AppText>
      ) : null}

      {look ? (
        <View style={styles.row}>
          <PressableScale
            onPress={() => run('natural', focus ? [focus] : [])}
            disabled={!focus || running}
            style={[styles.choice, styles.choiceOn]}
            accessibilityRole="button"
            accessibilityHint={editT('editAutoStyleNaturalHint')}
          >
            <AppText variant="caption">{running ? editT('editAutoReading') : editT('editAutoStyleNatural')}</AppText>
          </PressableScale>
          <PressableScale
            onPress={() => run('bw', focus ? [focus] : [])}
            disabled={!focus || running}
            style={styles.choice}
            accessibilityRole="button"
            accessibilityHint={editT('editAutoStyleBwHint')}
          >
            <AppText variant="caption">{editT('editAutoStyleBw')}</AppText>
          </PressableScale>
          <PressableScale
            onPress={resetGrade}
            disabled={!focus || running}
            style={styles.choice}
            accessibilityRole="button"
            accessibilityLabel={editT('editAutoReset')}
          >
            <AppText variant="caption">{editT('editAutoReset')}</AppText>
          </PressableScale>
        </View>
      ) : (
        <>
          <Button
            title={running ? editT('editAutoReading') : editT('editAuto')}
            Icon={Sparkles}
            onPress={() => run('natural', focus ? [focus] : [])}
            disabled={!focus || running}
          />
          <AppText variant="small" tone="secondary">
            {editT('editAutoHelp')}
          </AppText>
        </>
      )}

      {running ? <ProgressBar progress={(Number(edit.percent) || 0) / 100} /> : null}
      {running ? (
        <Button title={editT('editAutoStop')} look="secondary" onPress={() => setNote(editT('editAutoStopUnwired'))} />
      ) : (
        <Button
          title={eventTitle}
          look={edit.status === 'done' ? 'secondary' : 'primary'}
          Icon={Sparkles}
          onPress={() => run(look || 'natural', list)}
          disabled={!list.length}
        />
      )}
      {running ? (
        <AppText variant="small" tone="secondary">
          {eventTitle}
        </AppText>
      ) : null}

      {note ? (
        <AppText variant="small" tone="danger">
          {note}
        </AppText>
      ) : null}
      {edit.error ? (
        <AppText variant="small" tone="danger">
          {edit.error}
        </AppText>
      ) : null}
    </View>
  );
}

const styles = StyleSheet.create({
  wrap: { gap: space.s8 },
  row: { flexDirection: 'row', flexWrap: 'wrap', gap: space.s8 },
  choice: {
    paddingHorizontal: space.s12,
    paddingVertical: space.s8,
    borderRadius: radius.full,
    borderWidth: 1,
    borderColor: colors.borderDefault,
    backgroundColor: colors.bgSurface,
  },
  choiceOn: { borderColor: colors.textPrimary, backgroundColor: colors.bgSubtle },
  off: { opacity: 0.5 },
  note: {
    gap: space.s8,
    padding: space.s16,
    borderRadius: radius.md,
    backgroundColor: colors.bgSubtle,
  },
});
