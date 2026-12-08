import React from 'react';
import { StyleSheet, View } from 'react-native';
import { SafeAreaView } from 'react-native-safe-area-context';
import AppText from '../../components/AppText';
import ScreenHeader from '../../components/ScreenHeader';
import { t } from '../../i18n';
import { colors, radius, space } from '../../styles/tokens';

const PAD = space.s20;

/*
 * editRender is not the desktop's grade yet. This screen does not run Auto, apply a preset,
 * or show a developed picture.
 */
export default function Edit({ navigation }) {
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

const styles = StyleSheet.create({
  safe: { flex: 1, backgroundColor: colors.bgApp },
  headerPad: { paddingHorizontal: PAD },
  body: { padding: PAD },
  note: {
    gap: space.s8,
    padding: space.s16,
    borderRadius: radius.md,
    backgroundColor: colors.bgSubtle,
  },
});
