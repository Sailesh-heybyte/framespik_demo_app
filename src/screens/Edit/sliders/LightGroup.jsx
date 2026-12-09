import React from 'react';
import { Sun } from 'lucide-react-native';
import { EDIT_LIGHT, formatExposure } from '../../../edit/desktopEditRules';
import EditGroup from './EditGroup';
import EditSlider from './EditSlider';
import { setKeyPatch } from './sliderMath';

// EditSliders.jsx:774-796. Exposure reads as stops; the stored number stays the slider.
export default function LightGroup({ source, open, onToggle, patch, disabled }) {
  return (
    <EditGroup
      title="Light"
      Icon={Sun}
      open={open}
      onToggle={onToggle}
      enabled={source.lightOn !== false}
      disabled={disabled}
      onEnabled={() => patch({ lightOn: source.lightOn === false })}
      onReset={() => patch(Object.fromEntries(EDIT_LIGHT.map(row => [row.id, 0])))}
    >
      {EDIT_LIGHT.map(row => (
        <EditSlider
          key={row.id}
          label={row.label}
          value={source[row.id] || 0}
          text={row.id === 'exposure' ? formatExposure(source.exposure) : undefined}
          disabled={disabled || source.lightOn === false}
          onChange={amount => patch(setKeyPatch(row.id, amount))}
        />
      ))}
    </EditGroup>
  );
}
