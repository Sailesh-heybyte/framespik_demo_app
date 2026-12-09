import React from 'react';
import { StyleSheet } from 'react-native';
import AppText from '../../../components/AppText';
import { space } from '../../../styles/tokens';

// Desktop Field: the uppercase kicker above a slider block (EditSliderControls.jsx:265).
export default function EditField({ children }) {
  return (
    <AppText variant="caption" tone="tertiary" style={styles.kicker}>
      {children}
    </AppText>
  );
}

const styles = StyleSheet.create({
  kicker: { marginTop: space.s8, letterSpacing: 0.8, textTransform: 'uppercase' },
});
