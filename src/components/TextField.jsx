import React, { useState } from 'react';
import { StyleSheet, TextInput, View } from 'react-native';
import AppText from './AppText';
import { colors, radius, space, type } from '../styles/tokens';

export default function TextField({ label, style, ...inputProps }) {
  const [isFocused, setIsFocused] = useState(false);
  return (
    <View style={[styles.wrap, style]}>
      {label ? (
        <AppText variant="small" tone="secondary">
          {label}
        </AppText>
      ) : null}
      <TextInput
        {...inputProps}
        onFocus={() => setIsFocused(true)}
        onBlur={() => setIsFocused(false)}
        placeholderTextColor={colors.textTertiary}
        style={[styles.input, isFocused && styles.focused]}
      />
    </View>
  );
}

const styles = StyleSheet.create({
  wrap: { gap: space.s6 },
  input: {
    ...type.label,
    color: colors.textPrimary,
    minHeight: 52,
    paddingHorizontal: space.s20,
    borderRadius: radius.full,
    borderWidth: 1,
    borderColor: colors.borderDefault,
    backgroundColor: colors.bgSurface,
  },
  focused: { borderColor: colors.textPrimary },
});
