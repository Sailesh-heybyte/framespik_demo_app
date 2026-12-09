import React from 'react';
import { StyleSheet, View } from 'react-native';
import { Pipette, Scale } from 'lucide-react-native';
import AppText from '../../../components/AppText';
import { EDIT_WB_SLIDERS } from '../../../edit/desktopEditRules';
import { space } from '../../../styles/tokens';
import EditGroup from './EditGroup';
import EditSelect from './EditSelect';
import EditSlider from './EditSlider';
import EditToolButton from './EditToolButton';
import { wbSliderPatch } from './sliderMath';
import { EDIT_WB_OPTIONS, WHITE_BALANCE_AUTO_WITHOUT_PHOTO, whiteBalancePatch } from './wbOptions';

const TEMP_TRACK = 'linear-gradient(90deg, #4c78e8, #e6e6ea 50%, #d2d64a)';
const TINT_TRACK = 'linear-gradient(90deg, #3cba6e, #e6e6ea 50%, #c84ad6)';

// EditSliders.jsx:692-772. White Balance, Temperature, Tint.
export default function WhiteBalanceGroup({
  source,
  open,
  onToggle,
  patch,
  disabled,
  tool,
  onPickTool,
  onAutoWhiteBalance,
}) {
  const choose = id => {
    if (id === 'auto') {
      if (typeof onAutoWhiteBalance === 'function') {
        onAutoWhiteBalance({ grade: source, patch });
        return;
      }
      patch(WHITE_BALANCE_AUTO_WITHOUT_PHOTO);
      return;
    }
    patch(whiteBalancePatch(id));
  };
  return (
    <EditGroup
      title="White Balance"
      Icon={Scale}
      open={open}
      onToggle={onToggle}
      enabled={source.wbOn !== false}
      disabled={disabled}
      onEnabled={() => patch({ wbOn: source.wbOn === false })}
      onReset={() => patch({ warmth: 0, tint: 0, whiteBalance: 'custom', wbOn: true })}
      aside={
        <EditToolButton
          label="White balance selector: click a neutral grey or white in the photo"
          active={tool === 'wb'}
          disabled={disabled}
          onPress={() => onPickTool('wb')}
          Icon={Pipette}
        />
      }
    >
      <View style={styles.choice}>
        <AppText variant="body" tone="secondary">
          White Balance
        </AppText>
        <EditSelect label="White balance" value={source.whiteBalance || 'custom'} options={EDIT_WB_OPTIONS} onChange={choose} />
      </View>
      {EDIT_WB_SLIDERS.map(row => (
        <EditSlider
          key={row.id}
          label={row.label}
          value={source[row.id] || 0}
          disabled={disabled || source.wbOn === false}
          track={row.track === 'temp' ? TEMP_TRACK : TINT_TRACK}
          onChange={amount => patch(wbSliderPatch(row.id, amount))}
        />
      ))}
    </EditGroup>
  );
}

const styles = StyleSheet.create({
  choice: {
    flexDirection: 'row',
    alignItems: 'center',
    justifyContent: 'space-between',
    gap: space.s12,
    paddingVertical: space.s8,
  },
});
