import React, { useRef, useState } from 'react';
import { PanResponder, StyleSheet, View } from 'react-native';
import Svg, { Circle, Line, Path } from 'react-native-svg';
import { CURVE_PAD } from '../../../edit/desktopEditRules';
import { colors, radius, space } from '../../../styles/tokens';
import { beginCurve, curvePointer, curveSpline, curveX, curveY, placeCurvePoint } from './curveMath';

function pointerAt(event, box) {
  const across = event.nativeEvent.locationX / (box.width || 1);
  const up = 1 - event.nativeEvent.locationY / (box.height || 1);
  return curvePointer(across, up);
}

// Desktop CurveBoard (EditSliderControls.jsx:269). Points stay in 0..1.
export default function CurveBoard({ points, stroke, onChange }) {
  const sorted = [...points].sort((a, b) => a[0] - b[0]);
  const drag = useRef(-1);
  const live = useRef(null);
  const onChangeRef = useRef(onChange);
  const sortedRef = useRef(sorted);
  const box = useRef({ width: 1, height: 1 });
  onChangeRef.current = onChange;
  sortedRef.current = sorted;
  const [, setTick] = useState(0);
  const shown = live.current || sorted;
  const path = curveSpline(shown);

  const responder = useRef(
    PanResponder.create({
      onStartShouldSetPanResponder: () => true,
      onMoveShouldSetPanResponder: () => true,
      onPanResponderTerminationRequest: () => false,
      onPanResponderGrant: event => {
        const [x, y] = pointerAt(event, box.current);
        const began = beginCurve(sortedRef.current, x, y);
        drag.current = began.index;
        live.current = began.list;
        setTick(count => count + 1);
        onChangeRef.current(began.list);
      },
      onPanResponderMove: event => {
        if (drag.current < 0 || !live.current) return;
        const [x, y] = pointerAt(event, box.current);
        const next = placeCurvePoint(live.current, drag.current, x, y);
        live.current = next;
        setTick(count => count + 1);
        onChangeRef.current(next);
      },
      onPanResponderRelease: () => {
        drag.current = -1;
        live.current = null;
        setTick(count => count + 1);
      },
      onPanResponderTerminate: () => {
        drag.current = -1;
        live.current = null;
        setTick(count => count + 1);
      },
    }),
  ).current;

  return (
    <View
      style={styles.board}
      onLayout={event => {
        box.current = {
          width: event.nativeEvent.layout.width || 1,
          height: event.nativeEvent.layout.height || 1,
        };
      }}
      {...responder.panHandlers}
    >
      <Svg viewBox="0 0 100 100" width="100%" height="100%">
        {[0, 1, 2, 3, 4].map(step => {
          const mark = curveX(step / 4);
          return (
            <React.Fragment key={step}>
              <Line x1={mark} y1={CURVE_PAD} x2={mark} y2={100 - CURVE_PAD} stroke="rgba(18,18,18,0.1)" strokeWidth="1" />
              <Line x1={CURVE_PAD} y1={mark} x2={100 - CURVE_PAD} y2={mark} stroke="rgba(18,18,18,0.1)" strokeWidth="1" />
            </React.Fragment>
          );
        })}
        <Line
          x1={curveX(0)}
          y1={curveY(0)}
          x2={curveX(1)}
          y2={curveY(1)}
          stroke="rgba(18,18,18,0.16)"
          strokeWidth="1"
        />
        <Path d={path} fill="none" stroke={stroke} strokeWidth="1.6" strokeLinejoin="round" strokeLinecap="round" />
        {shown.map(([x, y], index) => (
          <Circle
            key={`${index}-${x}-${y}`}
            cx={curveX(x)}
            cy={curveY(y)}
            r={index === 0 || index === shown.length - 1 ? 1.55 : 2.35}
            fill="#ffffff"
            stroke="#121212"
            strokeWidth="1.1"
          />
        ))}
      </Svg>
    </View>
  );
}

const styles = StyleSheet.create({
  board: {
    width: '100%',
    aspectRatio: 1,
    marginTop: space.s4,
    backgroundColor: colors.bgSurface,
    borderWidth: 1,
    borderColor: colors.borderSubtle,
    borderRadius: radius.sm,
    overflow: 'hidden',
  },
});
