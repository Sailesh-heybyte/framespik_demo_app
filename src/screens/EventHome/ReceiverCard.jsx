import React from 'react';
import { StyleSheet, View } from 'react-native';
import Animated, { FadeIn, FadeInDown, LinearTransition } from 'react-native-reanimated';
import { BookOpen, Power, Radio, Wifi } from 'lucide-react-native';
import AppText from '../../components/AppText';
import Button from '../../components/Button';
import Card from '../../components/Card';
import PulseDot from '../../components/PulseDot';
import DetailRow from './DetailRow';
import { openHotspotSettings, startReceiving, stopReceiving } from '../../engine';
import { useReceiverStore } from '../../store/useReceiverStore';
import { t } from '../../i18n';
import { colors, radius, space } from '../../styles/tokens';

// Off: one button. On: the four values to type into the camera, and the hotspot state.
export default function ReceiverCard({ event, onOpenSetup }) {
  const status = useReceiverStore(state => state.status);
  const error = useReceiverStore(state => state.error);
  const info = useReceiverStore(state => state.info);

  const address = info?.addresses?.[0];
  const isOn = status === 'on';

  return (
    <Animated.View layout={LinearTransition.duration(260)}>
      <Card>
        <View style={styles.head}>
          {isOn ? (
            <PulseDot color={colors.success} />
          ) : (
            <View style={styles.icon}>
              <Radio size={20} strokeWidth={1.5} color={colors.accent} />
            </View>
          )}
          <View style={styles.flex}>
            <AppText variant="title">{isOn ? t('receiverOn') : t('receiverTitle')}</AppText>
            {!isOn ? (
              <AppText variant="small" tone="secondary">
                {t('receiverHint')}
              </AppText>
            ) : null}
          </View>
          {isOn ? (
            <Button title={t('receiverStop')} look="secondary" size="sm" Icon={Power} onPress={stopReceiving} />
          ) : null}
        </View>

        {!isOn ? (
          <>
            {error ? (
              <AppText variant="small" tone="danger">
                {t('receiverFailed', { message: error })}
              </AppText>
            ) : null}
            <Button
              title={status === 'starting' ? t('receiverStarting') : t('receiverStart')}
              look="accent"
              isLoading={status === 'starting'}
              onPress={() => startReceiving(event)}
            />
          </>
        ) : (
          <Animated.View entering={FadeInDown.duration(320)} style={styles.details}>
            {address ? (
              <>
                <View style={styles.row}>
                  <DetailRow label={t('receiverAddress')} value={address.ip} />
                  <DetailRow label={t('receiverPort')} value={String(info.port)} />
                </View>
                <View style={styles.row}>
                  <DetailRow label={t('receiverUser')} value="cam1" hint={t('receiverUsers')} />
                  <DetailRow label={t('receiverPassword')} value={info.password} />
                </View>
                {!address.isHotspot ? (
                  <AppText variant="small" tone="accent">
                    {t('receiverOtherAddress', { name: address.name })}
                  </AppText>
                ) : null}
              </>
            ) : (
              <Animated.View entering={FadeIn} style={styles.warning}>
                <Wifi size={18} strokeWidth={1.5} color={colors.accentText} />
                <AppText variant="body" tone="accent" style={styles.flex}>
                  {t('receiverNoHotspot')}
                </AppText>
              </Animated.View>
            )}
            <View style={styles.row}>
              <Button
                title={t('hotspotSettings')}
                look="secondary"
                size="sm"
                Icon={Wifi}
                onPress={openHotspotSettings}
                style={styles.flex}
              />
              <Button
                title={t('cameraSetup')}
                look="primary"
                size="sm"
                Icon={BookOpen}
                onPress={onOpenSetup}
                style={styles.flex}
              />
            </View>
          </Animated.View>
        )}
      </Card>
    </Animated.View>
  );
}

const styles = StyleSheet.create({
  head: { flexDirection: 'row', alignItems: 'center', gap: space.s12 },
  icon: {
    width: 44,
    aspectRatio: 1,
    borderRadius: radius.md,
    alignItems: 'center',
    justifyContent: 'center',
    backgroundColor: colors.accentSubtle,
  },
  flex: { flex: 1 },
  details: { gap: space.s8 },
  row: { flexDirection: 'row', gap: space.s8 },
  warning: {
    flexDirection: 'row',
    alignItems: 'center',
    gap: space.s8,
    padding: space.s12,
    borderRadius: radius.md,
    backgroundColor: colors.accentSubtle,
  },
});
