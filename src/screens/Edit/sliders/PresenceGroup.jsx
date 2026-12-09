import React from 'react';
import { Sparkles } from 'lucide-react-native';
import { EDIT_PRESENCE } from '../../../edit/desktopEditRules';
import EditGroup from './EditGroup';
import EditSlider from './EditSlider';
import { setKeyPatch } from './sliderMath';

// EditSliders.jsx:797-817.
export default function PresenceGroup({ source, open, onToggle, patch, disabled }) {
  return (
    <EditGroup
      title="Presence"
      Icon={Sparkles}
      open={open}
      onToggle={onToggle}
      enabled={source.presenceOn !== false}
      disabled={disabled}
      onEnabled={() => patch({ presenceOn: source.presenceOn === false })}
      onReset={() => patch(Object.fromEntries(EDIT_PRESENCE.map(row => [row.id, 0])))}
    >
      {EDIT_PRESENCE.map(row => (
        <EditSlider
          key={row.id}
          label={row.label}
          value={source[row.id] || 0}
          disabled={disabled || source.presenceOn === false}
          onChange={amount => patch(setKeyPatch(row.id, amount))}
        />
      ))}
    </EditGroup>
  );
}
