import React, { useEffect, useRef, useState } from 'react';
import { ScrollView, StyleSheet, TextInput, View } from 'react-native';
import { Check, ChevronDown, Plus, Upload, X } from 'lucide-react-native';
import AppText from '../../components/AppText';
import Button from '../../components/Button';
import PressableScale from '../../components/PressableScale';
import {
  flattenGroups,
  lookLabel,
  orderPresetGroups,
  PRESET_USER_GROUP_NAMES,
  presetBase,
} from '../../edit/desktopEditRules';
import { colors, radius, space, type } from '../../styles/tokens';

/*
 * The Presets block ColorStep shows in the edit column (EditSliders.jsx group
 * "Presets", LookMenu in editSliders/EditSliderControls.jsx). Group order is
 * orderPresetGroups. Applying a preset is applyValues: presetBase, then the
 * preset's values, then { preset: id }, merged with patch().
 */

function byLowerName(a, b) {
  const left = String(a?.name || '').toLowerCase();
  const right = String(b?.name || '').toLowerCase();
  if (left < right) return -1;
  if (left > right) return 1;
  return 0;
}

function groupsFrom(groups, presets) {
  if (Array.isArray(groups)) return groups;
  const list = Array.isArray(presets) ? presets.filter(Boolean) : [];
  const order = [];
  const byGroup = new Map();
  list.forEach(item => {
    const name = item.group || '';
    if (!byGroup.has(name)) {
      byGroup.set(name, []);
      order.push(name);
    }
    byGroup.get(name).push(item);
  });
  return order.map(name => {
    const items = byGroup.get(name);
    return {
      group: name,
      items: PRESET_USER_GROUP_NAMES.has(name) ? [...items].sort(byLowerName) : items,
    };
  });
}

/** EditSliders patch(): the defaults, then the current grade, then the change. */
export function patchGrade(grade, next) {
  return { strength: 100, whiteBalance: 'custom', profile: 'color', ...(grade || {}), ...(next || {}) };
}

/** EditSliders applyValues(): a preset starts from a clean grade, then its own values. */
export function applyPresetGrade(grade, values, extra) {
  return patchGrade(grade, { ...presetBase(), ...(values || {}), ...(extra || {}) });
}

function valuesForSave(grade) {
  const values = { ...(grade || {}) };
  delete values.preset;
  delete values.crop;
  delete values.cropOn;
  return values;
}

export default function PresetList({
  grade,
  onGrade,
  groups,
  presets,
  disabled = false,
  photoPath = '',
  onResolve,
  onCreate,
  onDelete,
  onImport,
  onRefresh,
}) {
  const gradeRef = useRef(grade);
  gradeRef.current = grade;
  const [open, setOpen] = useState(false);
  const [naming, setNaming] = useState(false);
  const [name, setName] = useState('');
  const [note, setNote] = useState('');

  useEffect(() => {
    if (disabled) setOpen(false);
  }, [disabled]);

  const ordered = orderPresetGroups(groupsFrom(groups, presets));
  const value = grade?.preset || '';
  const current = flattenGroups(ordered).find(item => item.id === value);
  const hasGroups = ordered.some(group => group.group || group.items?.length);
  const emit = next => {
    if (typeof onGrade === 'function') onGrade(next);
  };

  const applyLook = async id => {
    if (disabled) return;
    const known = ordered;
    if (!id) {
      emit(patchGrade(gradeRef.current, { preset: '' }));
      return;
    }
    setNote('');
    let resolved = null;
    let error = '';
    if (typeof onResolve === 'function') {
      try {
        const row = await onResolve(id, photoPath);
        if (row?.ok && row.json?.values && typeof row.json.values === 'object') resolved = row.json.values;
        else error = row?.error || '';
      } catch (caught) {
        error = caught?.message || '';
      }
    }
    if (resolved && Object.keys(resolved).length) {
      emit(applyPresetGrade(gradeRef.current, resolved, { preset: id }));
      return;
    }
    const cached = flattenGroups(known).find(entry => entry.id === id);
    const cachedValues = cached?.values && typeof cached.values === 'object' ? cached.values : null;
    if (cachedValues && Object.keys(cachedValues).length) {
      emit(applyPresetGrade(gradeRef.current, cachedValues, { preset: id }));
      return;
    }
    setNote(error || 'That preset could not be applied.');
  };

  const beginCreate = () => {
    setOpen(false);
    setNaming(true);
    setName('');
    setNote('');
  };

  const cancelCreate = () => {
    setNaming(false);
    setName('');
    setNote('');
  };

  const saveNamedPreset = async () => {
    if (disabled) return;
    const clean = name.trim();
    if (!clean) {
      setNote('Give the preset a name.');
      return;
    }
    if (typeof onCreate !== 'function') {
      setNote('NOT-PORTED: Create Preset needs onCreate (desktop create_preset). The phone engine has no save-preset call.');
      return;
    }
    let row;
    try {
      row = await onCreate(clean, valuesForSave(gradeRef.current));
    } catch (caught) {
      setNote(caught?.message || 'That preset could not be saved.');
      return;
    }
    if (!row?.ok) {
      setNote(row?.error || 'That preset could not be saved.');
      return;
    }
    setNaming(false);
    setName('');
    setNote('');
    if (typeof onRefresh === 'function') onRefresh();
    emit(patchGrade(gradeRef.current, { preset: row.json?.id || '' }));
  };

  const deletePreset = async id => {
    if (disabled) return;
    if (typeof onDelete !== 'function') {
      setNote('NOT-PORTED: deleting a preset needs onDelete (desktop delete_preset). The phone engine has no delete-preset call.');
      return;
    }
    let row;
    try {
      row = await onDelete(id);
    } catch (caught) {
      setNote(caught?.message || 'That preset could not be deleted.');
      return;
    }
    if (!row?.ok) {
      setNote(row?.error || 'That preset could not be deleted.');
      return;
    }
    if ((gradeRef.current?.preset || '') === id) emit(patchGrade(gradeRef.current, { preset: '' }));
    if (typeof onRefresh === 'function') onRefresh();
  };

  const importPicked = async () => {
    if (disabled) return;
    setOpen(false);
    if (typeof onImport !== 'function') {
      setNote('NOT-PORTED: Import Preset needs onImport. The phone call is importEditPreset (document picker); this list does not open it.');
      return;
    }
    let row;
    try {
      row = await onImport();
    } catch (caught) {
      setNote(caught?.message || 'That preset could not be imported.');
      return;
    }
    if (!row || row.ok === false) {
      setNote(row?.error || 'That preset could not be imported.');
      return;
    }
    const body = row.json && typeof row.json === 'object' ? row.json : row;
    setNote('');
    if (typeof onRefresh === 'function') onRefresh();
    if (body.values) {
      emit(applyPresetGrade(gradeRef.current, body.values, { preset: body.id || '' }));
      return;
    }
    applyLook(body.id);
  };

  return (
    <View style={styles.section}>
      <AppText variant="label">Presets</AppText>
      <PressableScale
        disabled={disabled}
        onPress={() => setOpen(isOpen => !isOpen)}
        accessibilityRole="button"
        accessibilityLabel="Presets"
        accessibilityState={{ expanded: open, disabled }}
        style={[styles.select, open && styles.selectOpen, disabled && styles.off]}
      >
        <AppText variant="label" numberOfLines={1} style={styles.selectValue}>
          {current ? lookLabel(current) : 'Select Preset'}
        </AppText>
        <View style={open ? styles.chevronOpen : undefined}>
          <ChevronDown size={18} strokeWidth={1.5} color={colors.textPrimary} />
        </View>
      </PressableScale>

      {open ? (
        <View style={styles.menu} accessibilityRole="menu" accessibilityLabel="Presets">
          <PressableScale
            disabled={disabled}
            onPress={beginCreate}
            accessibilityRole="menuitem"
            style={[styles.action, disabled && styles.off]}
          >
            <Plus size={16} strokeWidth={1.5} color={colors.textPrimary} />
            <AppText variant="body">Create Preset</AppText>
          </PressableScale>
          <PressableScale
            disabled={disabled}
            onPress={importPicked}
            accessibilityRole="menuitem"
            style={[styles.action, disabled && styles.off]}
          >
            <Upload size={16} strokeWidth={1.5} color={colors.textPrimary} />
            <AppText variant="body">Import Preset</AppText>
          </PressableScale>
          {hasGroups ? (
            <>
              <View style={styles.rule} />
              <ScrollView style={styles.menuScroll} nestedScrollEnabled keyboardShouldPersistTaps="handled">
                {ordered.map((group, groupIndex) => {
                  const rows = group.items || [];
                  if (!group.group && !rows.length) return null;
                  return (
                    <View key={`${group.group || 'Looks'}-${groupIndex}`}>
                      {group.group ? (
                        <AppText variant="caption" tone="secondary" style={styles.groupHead}>
                          {group.group}
                        </AppText>
                      ) : null}
                      {rows.map((item, index) => {
                        const on = item.id === value;
                        return (
                          <View key={`${item.id || lookLabel(item)}-${index}`} style={styles.itemRow}>
                            <PressableScale
                              disabled={disabled}
                              onPress={() => {
                                setOpen(false);
                                applyLook(item.id);
                              }}
                              accessibilityRole="menuitem"
                              accessibilityState={{ selected: on, disabled }}
                              style={[styles.item, on && styles.itemOn]}
                            >
                              <AppText variant="body" numberOfLines={1} style={styles.itemLabel}>
                                {lookLabel(item)}
                              </AppText>
                              {on ? <Check size={16} strokeWidth={1.5} color={colors.textPrimary} /> : null}
                            </PressableScale>
                            {item.deletable ? (
                              <PressableScale
                                disabled={disabled}
                                onPress={() => deletePreset(item.id)}
                                accessibilityRole="button"
                                accessibilityLabel={`Delete ${lookLabel(item)}`}
                                style={styles.forget}
                              >
                                <X size={16} strokeWidth={1.5} color={colors.textSecondary} />
                              </PressableScale>
                            ) : null}
                          </View>
                        );
                      })}
                    </View>
                  );
                })}
              </ScrollView>
            </>
          ) : null}
        </View>
      ) : null}

      {naming ? (
        <View style={styles.nameRow}>
          <TextInput
            value={name}
            maxLength={80}
            placeholder="Preset name"
            placeholderTextColor={colors.textTertiary}
            accessibilityLabel="Preset name"
            autoFocus
            editable={!disabled}
            onChangeText={setName}
            onSubmitEditing={saveNamedPreset}
            onKeyPress={event => {
              if (event.nativeEvent.key === 'Escape') cancelCreate();
            }}
            style={styles.nameInput}
          />
          <Button title="Save" size="sm" disabled={disabled} onPress={saveNamedPreset} />
          <PressableScale onPress={cancelCreate} accessibilityRole="button" accessibilityLabel="Cancel" style={styles.forget}>
            <X size={16} strokeWidth={1.5} color={colors.textPrimary} />
          </PressableScale>
        </View>
      ) : null}

      {note ? (
        <AppText variant="small" tone="secondary">
          {note}
        </AppText>
      ) : null}
    </View>
  );
}

const styles = StyleSheet.create({
  section: { gap: space.s8 },
  select: {
    minHeight: 40,
    paddingHorizontal: space.s16,
    borderRadius: radius.full,
    borderWidth: 1,
    borderColor: colors.borderDefault,
    backgroundColor: colors.bgSurface,
    flexDirection: 'row',
    alignItems: 'center',
    gap: space.s8,
  },
  selectOpen: { borderColor: colors.textPrimary },
  selectValue: { flex: 1 },
  chevronOpen: { transform: [{ rotate: '180deg' }] },
  off: { opacity: 0.4 },
  menu: {
    borderRadius: radius.md,
    borderWidth: 1,
    borderColor: colors.borderDefault,
    backgroundColor: colors.bgSurface,
    overflow: 'hidden',
  },
  menuScroll: { maxHeight: space.s64 * 5 },
  action: {
    flexDirection: 'row',
    alignItems: 'center',
    gap: space.s8,
    paddingHorizontal: space.s12,
    paddingVertical: space.s8,
  },
  rule: { height: StyleSheet.hairlineWidth, backgroundColor: colors.borderSubtle },
  groupHead: { paddingHorizontal: space.s12, paddingTop: space.s8, paddingBottom: space.s4 },
  itemRow: { flexDirection: 'row', alignItems: 'center' },
  item: {
    flex: 1,
    flexDirection: 'row',
    alignItems: 'center',
    gap: space.s8,
    paddingHorizontal: space.s12,
    paddingVertical: space.s8,
  },
  itemOn: { backgroundColor: colors.bgSubtle },
  itemLabel: { flex: 1 },
  forget: { minWidth: 36, minHeight: 36, alignItems: 'center', justifyContent: 'center' },
  nameRow: { flexDirection: 'row', alignItems: 'center', gap: space.s8 },
  nameInput: {
    ...type.label,
    flex: 1,
    color: colors.textPrimary,
    minHeight: 40,
    paddingHorizontal: space.s16,
    borderRadius: radius.full,
    borderWidth: 1,
    borderColor: colors.borderDefault,
    backgroundColor: colors.bgSurface,
  },
});
