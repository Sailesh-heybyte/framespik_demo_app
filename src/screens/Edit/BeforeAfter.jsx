import React, { useEffect, useRef, useState } from 'react';
import { Image, StyleSheet, View } from 'react-native';
import AppText from '../../components/AppText';
import PressableScale from '../../components/PressableScale';
import { EDIT_ENABLED, editT } from '../../i18n/en.edit';
import { t } from '../../i18n';
import { useCullStore } from '../../store/useCullStore';
import { useReceiverStore } from '../../store/useReceiverStore';
import { colors, radius, space } from '../../styles/tokens';

/*
 * The desktop compare stage (ColorStep.jsx). Modes are Split / Before / After
 * (colorStepConfig.jsx COMPARE). The split line moves from a press on the photo.
 * Zoom follows ColorStep zoomAt: double-tap goes to 2.5 or back to fit, a two-finger
 * pinch stays between 1 and ZOOM_MAX (6), and a drag pans only while zoomed.
 * Before / After is shown once gradeHasEdits is true (colorStepEdits.js).
 * Crop handles, masks and the colour pickers stay on the desktop; this view shows
 * the full frame.
 */

const ZOOM_MAX = 6;
const SPLIT_GRAB = 26;
const DOUBLE_TAP_MS = 300;

const EDIT_KEYS = [
  'warmth',
  'tint',
  'exposure',
  'contrast',
  'highlights',
  'shadows',
  'whites',
  'blacks',
  'texture',
  'clarity',
  'dehaze',
  'vibrance',
  'saturation',
  'fade',
  'highlightTone',
  'shadowTone',
  'vignette',
  'vignetteRound',
  'vignetteHighlights',
  'grain',
  'sharpen',
  'sharpenMask',
  'noiseLuma',
  'noiseColor',
  'calShadowTint',
  'calRedHue',
  'calRedSat',
  'calGreenHue',
  'calGreenSat',
  'calBlueHue',
  'calBlueSat',
  'noiseLumaContrast',
  'lensVignette',
  'defringePurple',
  'defringeGreen',
  'perspVertical',
  'perspHorizontal',
  'perspRotate',
  'perspAspect',
  'perspX',
  'perspY',
];

const COMPARE = [
  { id: 'split', labelKey: 'editCompareSplit' },
  { id: 'before', labelKey: 'editCompareBefore' },
  { id: 'after', labelKey: 'editCompareAfter' },
];

function curveIsEdited(points) {
  if (!Array.isArray(points) || points.length < 2) {
    return false;
  }
  if (points.length !== 2) {
    return true;
  }
  return points.some(point => Math.abs(Number(point[0]) - Number(point[1])) > 0.001);
}

function cropNumber(value, fallback) {
  const amount = Number(value);
  return Number.isFinite(amount) ? amount : fallback;
}

function cropOf(grade) {
  const crop = grade?.crop && typeof grade.crop === 'object' ? grade.crop : {};
  const left = Math.max(0, Math.min(1, cropNumber(crop.left, 0)));
  const top = Math.max(0, Math.min(1, cropNumber(crop.top, 0)));
  const right = Math.max(left, Math.min(1, cropNumber(crop.right, 1)));
  const bottom = Math.max(top, Math.min(1, cropNumber(crop.bottom, 1)));
  const angle = Math.max(-45, Math.min(45, cropNumber(crop.angle, 0)));
  return { left, top, right, bottom, angle, aspect: crop.aspect || 'original' };
}

function cropIsWhole(crop) {
  return crop.left === 0 && crop.top === 0 && crop.right === 1 && crop.bottom === 1 && !crop.angle;
}

// colorStepEdits.js gradeHasEdits. The compare control appears only after this is true.
export function gradeHasEdits(grade) {
  const source = grade || {};
  if (EDIT_KEYS.some(key => Number(source[key]))) {
    return true;
  }
  if (source.whiteBalance && source.whiteBalance !== 'custom') {
    return true;
  }
  if (source.profile && source.profile !== 'color' && source.profile !== 'adobe-color') {
    return true;
  }
  if (source.lensCa || source.lensProfile) {
    return true;
  }
  if (source.preset) {
    return true;
  }
  if (source.parametric && ['shadows', 'darks', 'lights', 'highlights'].some(key => Number(source.parametric[key]))) {
    return true;
  }
  if (source.grayMixer && Object.values(source.grayMixer).some(value => Number(value))) {
    return true;
  }
  if (Array.isArray(source.masks) && source.masks.length) {
    return true;
  }
  if (source.orientation && (Number(source.orientation.rotate) || source.orientation.flip)) {
    return true;
  }
  if (source.cropOn !== false && source.crop && !cropIsWhole(cropOf(source))) {
    return true;
  }
  const hsl = source.hsl || {};
  if (
    Object.values(hsl).some(
      row => row && (Number(row.hue) || Number(row.saturation) || Number(row.sat) || Number(row.luminance) || Number(row.lum)),
    )
  ) {
    return true;
  }
  const curves = source.curves || {};
  if (['luma', 'red', 'green', 'blue'].some(id => curveIsEdited(curves[id]))) {
    return true;
  }
  const grading = source.grading || {};
  return ['shadows', 'midtones', 'highlights', 'global'].some(id => {
    const row = grading[id];
    return row && (Number(row.hue) || Number(row.sat) || Number(row.lum));
  });
}

function fileUri(path) {
  if (!path) {
    return '';
  }
  if (/^(file|content|https?):\/\//.test(path)) {
    return path;
  }
  return `file://${path}`;
}

function sizeOf(event) {
  const source = event?.nativeEvent?.source;
  const width = Number(source?.width) || 0;
  const height = Number(source?.height) || 0;
  return width && height ? { width, height } : null;
}

// fitEditOnOriginal: a gap above 5% fills the before frame; a smaller gap is centred, not stretched.
function afterFit(before, after) {
  if (!before || !after || (after.width === before.width && after.height === before.height)) {
    return 'stretch';
  }
  const gap = Math.max(Math.abs(after.width - before.width) / before.width, Math.abs(after.height - before.height) / before.height);
  return gap > 0.05 ? 'stretch' : 'contain';
}

function fitSize(width, height, ratio) {
  const fitW = Math.min(width, height * ratio);
  return { fitW, fitH: fitW / ratio };
}

function clampZoom(scale, dx, dy, holder, ratio) {
  if (scale <= 1 || !holder?.width) {
    return { scale: 1, dx: 0, dy: 0 };
  }
  const { fitW, fitH } = fitSize(holder.width, holder.height, ratio);
  const maxX = Math.max(0, (fitW * scale - holder.width) / 2);
  const maxY = Math.max(0, (fitH * scale - holder.height) / 2);
  return {
    scale,
    dx: Math.min(maxX, Math.max(-maxX, dx)),
    dy: Math.min(maxY, Math.max(-maxY, dy)),
  };
}

function zoomAt(current, scale, pageX, pageY, holder, ratio) {
  const next = Math.max(1, Math.min(ZOOM_MAX, scale));
  if (!holder?.width || next === current.scale) {
    return current;
  }
  if (next === 1) {
    return { scale: 1, dx: 0, dy: 0 };
  }
  const px = pageX - (holder.x + holder.width / 2);
  const py = pageY - (holder.y + holder.height / 2);
  const grow = next / current.scale;
  return clampZoom(next, px - (px - current.dx) * grow, py - (py - current.dy) * grow, holder, ratio);
}

function touchDistance(touches) {
  const dx = touches[0].pageX - touches[1].pageX;
  const dy = touches[0].pageY - touches[1].pageY;
  return Math.hypot(dx, dy);
}

function touchMidpoint(touches) {
  return {
    x: (touches[0].pageX + touches[1].pageX) / 2,
    y: (touches[0].pageY + touches[1].pageY) / 2,
  };
}

export default function BeforeAfter({
  enabled = EDIT_ENABLED,
  photoId = '',
  beforePath = '',
  afterPath = '',
  grade = null,
  retouch = false,
  strengthId = 'M',
}) {
  const photo = useReceiverStore(state => (photoId ? state.photos[photoId] : null));
  const preview = useCullStore(state => (photoId ? state.edit.previews?.[photoId] : '') || '');
  const editStatus = useCullStore(state => state.edit.status);
  const [compare, setCompare] = useState('split');
  const [split, setSplit] = useState(50);
  const [zoom, setZoom] = useState({ scale: 1, dx: 0, dy: 0 });
  const [box, setBox] = useState({ width: 0, height: 0 });
  const [beforeSize, setBeforeSize] = useState(null);
  const [afterSize, setAfterSize] = useState(null);
  const frameRef = useRef(null);
  const frameBox = useRef({ x: 0, y: 0, width: 0, height: 0 });
  const splitRef = useRef(50);
  const zoomRef = useRef(zoom);
  const viewRef = useRef('after');
  const drag = useRef(null);
  const lastTap = useRef(0);
  const ratioRef = useRef(1.5);
  const boxRef = useRef({ width: 0, height: 0 });
  const canZoomRef = useRef(false);
  const held = useRef({ photoId: '', before: '', after: '' });

  const before = beforePath || photo?.jpegPath || photo?.thumbPath || '';
  const after = enabled ? afterPath || preview || photo?.editPath || '' : '';
  const working = editStatus === 'running';
  const hasEdits = Boolean(grade) && gradeHasEdits(grade);
  const viewCompare = hasEdits ? compare : 'after';
  const samePhoto = held.current.photoId === photoId && photoId !== '';
  const shownBefore = before || (samePhoto ? held.current.before : '');
  const shownAfter = after || (samePhoto ? held.current.after : '');

  splitRef.current = split;
  zoomRef.current = zoom;
  viewRef.current = viewCompare;
  boxRef.current = box;
  canZoomRef.current = Boolean(shownBefore && shownAfter);
  const ratio = beforeSize ? beforeSize.width / beforeSize.height : 1.5;
  ratioRef.current = ratio;

  useEffect(() => {
    setZoom({ scale: 1, dx: 0, dy: 0 });
    setBeforeSize(null);
    setAfterSize(null);
  }, [photoId]);

  useEffect(() => {
    if (photoId && before && after) {
      held.current = { photoId, before, after };
    }
  }, [after, before, photoId]);

  const rememberBox = () => {
    frameRef.current?.measureInWindow((x, y, width, height) => {
      if (width) {
        frameBox.current = { x, y, width, height };
      }
    });
  };

  const applyZoom = next => {
    zoomRef.current = next;
    setZoom(next);
  };

  const onLayout = event => {
    const { width, height } = event.nativeEvent.layout;
    setBox(current => (current.width === width && current.height === height ? current : { width, height }));
    rememberBox();
  };

  const responder = {
    onStartShouldSetResponder: () => true,
    onMoveShouldSetResponder: () => true,
    onResponderGrant: event => {
      rememberBox();
      const touches = event.nativeEvent.touches || [];
      const now = Date.now();
      if (touches.length === 1 && canZoomRef.current && now - lastTap.current < DOUBLE_TAP_MS) {
        lastTap.current = 0;
        drag.current = null;
        const touch = touches[0];
        const holder = holderFrom(touch, frameBox.current, boxRef.current);
        if (zoomRef.current.scale > 1) {
          applyZoom({ scale: 1, dx: 0, dy: 0 });
        } else {
          applyZoom(zoomAt(zoomRef.current, 2.5, touch.pageX, touch.pageY, holder, ratioRef.current));
        }
        return;
      }
      lastTap.current = now;
      if (touches.length >= 2 && canZoomRef.current) {
        drag.current = { kind: 'pinch', dist: touchDistance(touches), zoom: zoomRef.current };
        return;
      }
      const touch = touches[0];
      if (!touch) {
        return;
      }
      const holder = holderFrom(touch, frameBox.current, boxRef.current);
      const lineX = holder.x + (holder.width * splitRef.current) / 100;
      const zoomed = zoomRef.current.scale > 1;
      if (zoomed && canZoomRef.current && (viewRef.current !== 'split' || Math.abs(touch.pageX - lineX) > SPLIT_GRAB)) {
        drag.current = { kind: 'pan', startX: touch.pageX, startY: touch.pageY, zoom: zoomRef.current };
        return;
      }
      if (viewRef.current !== 'split') {
        drag.current = null;
        return;
      }
      drag.current = { kind: 'split', holder };
      setSplit(splitFrom(touch.pageX, holder, splitRef.current));
    },
    onResponderMove: event => {
      const live = drag.current;
      const touches = event.nativeEvent.touches || [];
      if (!live) {
        return;
      }
      if (live.kind === 'pinch' && touches.length >= 2 && live.dist) {
        const mid = touchMidpoint(touches);
        const holder = frameBox.current.width ? frameBox.current : holderFrom(touches[0], frameBox.current, boxRef.current);
        applyZoom(zoomAt(live.zoom, live.zoom.scale * (touchDistance(touches) / live.dist), mid.x, mid.y, holder, ratioRef.current));
        return;
      }
      const touch = touches[0];
      if (!touch) {
        return;
      }
      if (live.kind === 'split') {
        setSplit(splitFrom(touch.pageX, live.holder.width ? live.holder : holderFrom(touch, frameBox.current, boxRef.current), splitRef.current));
        return;
      }
      if (live.kind === 'pan') {
        const holder = frameBox.current.width ? frameBox.current : holderFrom(touch, frameBox.current, boxRef.current);
        applyZoom(
          clampZoom(
            live.zoom.scale,
            live.zoom.dx + (touch.pageX - live.startX),
            live.zoom.dy + (touch.pageY - live.startY),
            holder,
            ratioRef.current,
          ),
        );
      }
    },
    onResponderRelease: () => {
      drag.current = null;
    },
    onResponderTerminate: () => {
      drag.current = null;
    },
  };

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

  const layer = layerBox(box, zoom);
  const splitLayer = layer.width ? (((split / 100) * box.width - layer.left) / layer.width) * 100 : split;
  const clipLeft = viewCompare === 'split' ? splitLayer : 0;
  const fit = afterFit(beforeSize, afterSize);
  const showFrame = Boolean(shownBefore) && (Boolean(shownAfter) || working || !hasEdits);
  const showBeforeLayer = viewCompare !== 'after' || working;
  const showAfterLayer = viewCompare !== 'before';
  const afterKind = grade?.preset ? 'preset' : grade?.autoStyle ? 'ai' : retouch ? 'retouch' : '';
  const letter = strengthId === 'H' || strengthId === 'high' ? 'H' : strengthId === 'L' || strengthId === 'low' ? 'L' : 'M';

  return (
    <View style={styles.wrap}>
      {hasEdits ? (
        <View style={styles.modes} accessibilityLabel={editT('editCompare')}>
          {COMPARE.map(mode => {
            const on = compare === mode.id;
            return (
              <PressableScale
                key={mode.id}
                onPress={() => {
                  if (mode.id === 'split') {
                    setSplit(50);
                  }
                  setCompare(mode.id);
                }}
                style={[styles.mode, on && styles.modeOn]}
                accessibilityRole="button"
                accessibilityState={{ selected: on }}
              >
                <AppText variant="caption" tone={on ? 'primary' : 'secondary'}>
                  {editT(mode.labelKey)}
                </AppText>
              </PressableScale>
            );
          })}
        </View>
      ) : null}

      {showFrame ? (
        <View ref={frameRef} style={[styles.frame, { aspectRatio: ratio }]} onLayout={onLayout} {...responder}>
          <View style={[styles.layer, layerStyle(layer)]}>
            {showBeforeLayer && shownBefore ? (
              <Image
                source={{ uri: fileUri(shownBefore) }}
                style={styles.image}
                resizeMode="contain"
                accessibilityLabel={t('editBefore')}
                onLoad={event => {
                  const next = sizeOf(event);
                  if (next) {
                    setBeforeSize(next);
                  }
                }}
              />
            ) : null}
            {showAfterLayer && (shownAfter || shownBefore) ? (
              <View style={[styles.afterClip, { left: `${clipLeft}%` }]}>
                <Image
                  source={{ uri: fileUri(shownAfter || shownBefore) }}
                  style={[
                    styles.image,
                    layer.width
                      ? { width: layer.width, height: layer.height, marginLeft: -((clipLeft / 100) * layer.width) }
                      : null,
                  ]}
                  resizeMode={shownAfter ? fit : 'contain'}
                  accessibilityLabel={t('editAfter')}
                  onLoad={event => {
                    const next = sizeOf(event);
                    if (next && shownAfter) {
                      setAfterSize(next);
                    }
                  }}
                />
              </View>
            ) : null}
          </View>
          {viewCompare === 'split' && !working ? <View style={[styles.handle, { left: `${split}%` }]} /> : null}
          {hasEdits && viewCompare !== 'after' && !working ? (
            <View style={[styles.badge, styles.badgeBefore]}>
              <AppText variant="caption" tone="inverse">
                {t('editBefore')}
              </AppText>
            </View>
          ) : null}
          {hasEdits && viewCompare !== 'before' && !working ? (
            <View style={[styles.badge, styles.badgeAfter]}>
              <AppText variant="caption" tone="inverse">
                {t('editAfter')}
              </AppText>
              {afterKind === 'preset' ? (
                <AppText variant="caption" tone="inverse">
                  {editT('editAfterPreset')}
                </AppText>
              ) : null}
              {afterKind === 'ai' ? (
                <AppText variant="caption" tone="inverse">
                  {editT('editAfterAi')}
                </AppText>
              ) : null}
              {afterKind === 'retouch' ? (
                <AppText variant="caption" tone="inverse">
                  {letter}
                </AppText>
              ) : null}
            </View>
          ) : null}
          {working ? (
            <View style={styles.working}>
              <AppText variant="caption" tone="inverse">
                {t('editRendering')}
              </AppText>
            </View>
          ) : null}
        </View>
      ) : (
        <View style={styles.note}>
          <AppText variant="body" tone="secondary">
            {working ? t('editRendering') : editT('editPreparing')}
          </AppText>
        </View>
      )}

      {zoom.scale > 1 ? (
        <PressableScale
          onPress={() => applyZoom({ scale: 1, dx: 0, dy: 0 })}
          style={styles.zoom}
          accessibilityRole="button"
          accessibilityLabel={editT('editZoomFit', { percent: Math.round(zoom.scale * 100) })}
        >
          <AppText variant="caption">{editT('editZoomFit', { percent: Math.round(zoom.scale * 100) })}</AppText>
        </PressableScale>
      ) : null}
    </View>
  );
}

function holderFrom(touch, measured, layout) {
  if (measured?.width) {
    return measured;
  }
  return {
    x: (touch?.pageX || 0) - (touch?.locationX || 0),
    y: (touch?.pageY || 0) - (touch?.locationY || 0),
    width: layout?.width || 0,
    height: layout?.height || 0,
  };
}

function splitFrom(pageX, holder, fallback) {
  if (!holder?.width) {
    return fallback;
  }
  return Math.min(100, Math.max(0, ((pageX - holder.x) / holder.width) * 100));
}

function layerBox(box, zoom) {
  if (!box.width || !box.height) {
    return { left: 0, top: 0, width: 0, height: 0 };
  }
  const width = box.width * zoom.scale;
  const height = box.height * zoom.scale;
  return {
    width,
    height,
    left: box.width / 2 + zoom.dx - width / 2,
    top: box.height / 2 + zoom.dy - height / 2,
  };
}

function layerStyle(layer) {
  if (!layer.width) {
    return styles.layerFill;
  }
  return { left: layer.left, top: layer.top, width: layer.width, height: layer.height };
}

const styles = StyleSheet.create({
  wrap: { gap: space.s12 },
  modes: { flexDirection: 'row', gap: space.s8 },
  mode: {
    paddingHorizontal: space.s12,
    paddingVertical: space.s8,
    borderRadius: radius.full,
    borderWidth: 1,
    borderColor: colors.borderDefault,
    backgroundColor: colors.bgSurface,
  },
  modeOn: { borderColor: colors.textPrimary, backgroundColor: colors.bgSubtle },
  frame: {
    width: '100%',
    borderRadius: radius.md,
    overflow: 'hidden',
    backgroundColor: colors.bgSubtle,
  },
  layer: { position: 'absolute' },
  layerFill: { top: 0, right: 0, bottom: 0, left: 0 },
  image: { width: '100%', height: '100%' },
  afterClip: { position: 'absolute', top: 0, right: 0, bottom: 0, overflow: 'hidden' },
  handle: {
    position: 'absolute',
    top: 0,
    bottom: 0,
    width: 2,
    marginLeft: -1,
    backgroundColor: colors.textInverse,
  },
  badge: {
    position: 'absolute',
    top: space.s12,
    flexDirection: 'row',
    alignItems: 'center',
    gap: space.s8,
    paddingHorizontal: space.s8,
    paddingVertical: space.s4,
    borderRadius: radius.full,
    backgroundColor: colors.bgInverse,
  },
  badgeBefore: { left: space.s12 },
  badgeAfter: { right: space.s12 },
  working: {
    position: 'absolute',
    left: space.s12,
    bottom: space.s12,
    paddingHorizontal: space.s8,
    paddingVertical: space.s4,
    borderRadius: radius.full,
    backgroundColor: colors.bgInverse,
  },
  zoom: {
    alignSelf: 'flex-start',
    paddingHorizontal: space.s12,
    paddingVertical: space.s8,
    borderRadius: radius.full,
    backgroundColor: colors.bgSubtle,
  },
  note: {
    gap: space.s8,
    padding: space.s16,
    borderRadius: radius.md,
    backgroundColor: colors.bgSubtle,
  },
});
