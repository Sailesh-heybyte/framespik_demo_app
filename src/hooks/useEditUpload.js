import { useCallback, useMemo } from 'react';
import { EDIT_ENABLED, editT } from '../i18n/en.edit';
import { useReceiverStore } from '../store/useReceiverStore';

/*
 * Upload of an edit (EDITING_PLAN 4.6). Desktop files land in Engine.renderEdit as
 *   events/<id>/edits/<photoId>.jpg
 *   events/<id>/analysis/<photoId>.edit.json
 *   events/<id>/analysis/<photoId>.xmp
 * The cloud names are photos/<photoId>/edit.jpg, edit.json and edit.xmp
 * (cloud/lib/store.js). A photo with no editPath is left out.
 *
 * Engine.uploadPhoto still writes edits = "not available" and does not send these
 * files. uploadEdits() does not call startUpload, so a press cannot record that
 * the edit went up.
 */

const SAFE_ID = /^[A-Za-z0-9._-]+$/;

export { EDIT_ENABLED };

export function editFilesForPhoto(photo) {
  if (!photo || typeof photo.id !== 'string' || !SAFE_ID.test(photo.id)) {
    return [];
  }
  if (typeof photo.editPath !== 'string' || !photo.editPath) {
    return [];
  }
  const local = localEditFiles(photo.editPath, photo.id);
  if (!local) {
    return [];
  }
  const dir = `photos/${photo.id}`;
  return [
    { photoId: photo.id, kind: 'json', local: local.json, cloud: `${dir}/edit.json` },
    { photoId: photo.id, kind: 'xmp', local: local.xmp, cloud: `${dir}/edit.xmp` },
    { photoId: photo.id, kind: 'jpeg', local: local.jpg, cloud: `${dir}/edit.jpg` },
  ];
}

function localEditFiles(editPath, photoId) {
  const parts = editPath.split(/[/\\]/);
  if (parts.length < 3) {
    return null;
  }
  const file = parts[parts.length - 1];
  const folder = parts[parts.length - 2];
  if (folder !== 'edits' || file !== `${photoId}.jpg`) {
    return null;
  }
  const slash = editPath.includes('\\') ? '\\' : '/';
  const eventDir = parts.slice(0, -2).join(slash);
  if (!eventDir) {
    return null;
  }
  return {
    jpg: editPath,
    json: [eventDir, 'analysis', `${photoId}.edit.json`].join(slash),
    xmp: [eventDir, 'analysis', `${photoId}.xmp`].join(slash),
  };
}

export function useEditUpload({ enabled = EDIT_ENABLED } = {}) {
  const photos = useReceiverStore(state => state.photos);
  const photoOrder = useReceiverStore(state => state.photoOrder);

  const listed = useMemo(() => {
    const ready = [];
    const heldBack = [];
    let withoutEdit = 0;
    photoOrder.forEach(id => {
      const photo = photos[id];
      if (!photo || typeof photo.editPath !== 'string' || !photo.editPath) {
        withoutEdit += 1;
        return;
      }
      const files = editFilesForPhoto(photo);
      if (files.length === 3) {
        ready.push({ photoId: id, files });
        return;
      }
      const reason = typeof photo.id === 'string' && SAFE_ID.test(photo.id) ? 'layout' : 'id';
      heldBack.push({ photoId: id, reason });
    });
    return { ready, heldBack, withoutEdit };
  }, [photoOrder, photos]);

  const uploadEdits = useCallback(() => {
    if (!enabled) {
      return { ok: false, sent: [], files: listed.ready, error: editT('editUploadDisabled') };
    }
    return { ok: false, sent: [], files: listed.ready, error: editT('editUploadUnwired') };
  }, [enabled, listed.ready]);

  const readyCount = listed.ready.length;
  const summary =
    readyCount === 0 ? editT('editUploadNone') : readyCount === 1 ? editT('editUploadReadyOne') : editT('editUploadReady', { count: readyCount });

  return {
    enabled,
    ready: listed.ready,
    heldBack: listed.heldBack,
    withoutEdit: listed.withoutEdit,
    summary,
    uploadEdits,
  };
}
