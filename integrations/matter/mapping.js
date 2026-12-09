// Pure mapping between the AmbiVision state and the Matter attributes of the bridge (no I/O, tested on its own).
// Three bridged devices, one per mode of the box (the modes are exclusive: switching one on switches the others off):
//   ambilight: dimmable light, on = capture mode (the LEDs follow the screen)
//   ambiance:  colour light, on = mood mode, colour = the fixed mood colour
//   music:     on/off plug, on = audio mode
// The brightness (OVERALL_BRIGHTNESS, 0-100 %) is shared by both lights.
import { MODE, SUBMODE_MOOD } from '../../public/protocol.js';

const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));

/** Matter level (1-254) -> percent (1-100), and back. */
export const levelToPct = (level) => clamp(Math.round((level * 100) / 254), 1, 100);
export const pctToLevel = (pct) => clamp(Math.round((pct * 254) / 100), 1, 254);

// --- Colour ----------------------------------------------------------------------------------------------------
const gammaEncode = (c) => (c <= 0.0031308 ? 12.92 * c : 1.055 * c ** (1 / 2.4) - 0.055);
const gammaDecode = (c) => (c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4);
const toByte = (v) => clamp(Math.round(v * 255), 0, 255);

/** Matter hue / saturation (0-254 each) -> RGB at full value. */
export function hsToRgb(hue, sat) {
  const h = ((hue / 254) * 360) % 360, s = clamp(sat / 254, 0, 1);
  const f = (n) => { const k = (n + h / 60) % 6; return 1 - s * Math.max(0, Math.min(k, 4 - k, 1)); };
  return { r: toByte(f(5)), g: toByte(f(3)), b: toByte(f(1)) };
}

/** RGB -> Matter hue / saturation (0-254). */
export function rgbToHs({ r, g, b }) {
  const R = r / 255, G = g / 255, B = b / 255;
  const max = Math.max(R, G, B), min = Math.min(R, G, B), d = max - min;
  let h = 0;
  if (d > 0) {
    if (max === R) h = ((G - B) / d) % 6;
    else if (max === G) h = (B - R) / d + 2;
    else h = (R - G) / d + 4;
    h *= 60; if (h < 0) h += 360;
  }
  return { hue: Math.round((h / 360) * 254) % 255, saturation: max > 0 ? Math.round((d / max) * 254) : 0 };
}

/** CIE xy (Matter currentX/currentY, 0-65535) -> RGB, brightest that fits (sRGB, D65). */
export function xyToRgb(X16, Y16) {
  const x = X16 / 65536, y = Math.max(Y16 / 65536, 1e-6);
  const Y = 1, Xc = (x / y) * Y, Zc = ((1 - x - y) / y) * Y;
  let r = 3.2406 * Xc - 1.5372 * Y - 0.4986 * Zc;
  let g = -0.9689 * Xc + 1.8758 * Y + 0.0415 * Zc;
  let b = 0.0557 * Xc - 0.2040 * Y + 1.0570 * Zc;
  r = Math.max(0, r); g = Math.max(0, g); b = Math.max(0, b);
  const m = Math.max(r, g, b) || 1;
  return { r: toByte(gammaEncode(r / m)), g: toByte(gammaEncode(g / m)), b: toByte(gammaEncode(b / m)) };
}

/** RGB -> CIE xy (0-65535). */
export function rgbToXy({ r, g, b }) {
  const R = gammaDecode(r / 255), G = gammaDecode(g / 255), B = gammaDecode(b / 255);
  const X = 0.4124 * R + 0.3576 * G + 0.1805 * B;
  const Y = 0.2126 * R + 0.7152 * G + 0.0722 * B;
  const Z = 0.0193 * R + 0.1192 * G + 0.9505 * B;
  const s = X + Y + Z;
  if (s <= 0) return { x: 20542, y: 21547 }; // black: D65 white point
  return { x: Math.round((X / s) * 65535), y: Math.round((Y / s) * 65535) };
}

/** Colour temperature in mireds -> RGB (Tanner Helland's fit of the black body, 1000-40000 K). */
export function miredsToRgb(mireds) {
  const t = clamp(1e6 / Math.max(mireds, 1), 1000, 40000) / 100;
  const r = t <= 66 ? 255 : 329.698727446 * (t - 60) ** -0.1332047592;
  const g = t <= 66 ? 99.4708025861 * Math.log(t) - 161.1195681661 : 288.1221695283 * (t - 60) ** -0.0755148492;
  const b = t >= 66 ? 255 : t <= 19 ? 0 : 138.5177312231 * Math.log(t - 10) - 305.0447927307;
  return { r: clamp(Math.round(r), 0, 255), g: clamp(Math.round(g), 0, 255), b: clamp(Math.round(b), 0, 255) };
}

/** Colour asked by a controller, from the ColorControl state (colorMode 0 = hue/sat, 1 = xy, 2 = temperature). */
export function colorFromMatter(cc) {
  if (cc.colorMode === 2) return miredsToRgb(cc.colorTemperatureMireds);
  if (cc.colorMode === 1) return xyToRgb(cc.currentX, cc.currentY);
  return hsToRgb(cc.currentHue, cc.currentSaturation);
}

// --- State ---------------------------------------------------------------------------------------------------
/** Matter attributes that reflect the state of the box (null fields: unknown yet). */
export function matterFromBox(st) {
  const mode = st.currentMode;
  const level = st.overallBrightness > 0 ? pctToLevel(st.overallBrightness) : null;
  const out = {
    ambilight: { on: mode === MODE.CAPTURE, level },
    ambiance: { on: mode === MODE.MOOD, level, color: null },
    music: { on: mode === MODE.AUDIO },
  };
  if (st.moodColor) {
    const c = st.moodColor;
    out.ambiance.color = { ...rgbToHs(c), ...rgbToXy(c) };
  }
  return out;
}

/**
 * Commands (build.* names, as /api/cmd takes them) for a change asked by a controller.
 * @param {object} st    current state of the box
 * @param {string} dev   'ambilight' | 'ambiance' | 'music'
 * @param {object} ask   { on?: boolean, level?: number, color?: {r,g,b} }
 */
export function commandsFor(st, dev, ask) {
  const mode = { ambilight: MODE.CAPTURE, ambiance: MODE.MOOD, music: MODE.AUDIO }[dev];
  const sub = { [MODE.CAPTURE]: st.captureMode || 1, [MODE.MOOD]: st.moodMode || SUBMODE_MOOD.MANUAL, [MODE.AUDIO]: st.audioMode || 1 };
  const list = [];
  if (ask.color) {
    // a colour is a fixed mood colour (MANUAL), whatever mood program was running
    list.push({ name: 'setColor', args: [ask.color] });
    sub[MODE.MOOD] = SUBMODE_MOOD.MANUAL;
    if (st.currentMode === MODE.MOOD) list.push({ name: 'setSubmode', args: [SUBMODE_MOOD.MANUAL] });
  }
  if (ask.level != null) list.push({ name: 'overallBrightness', args: [levelToPct(ask.level)] });
  if (ask.on === true && st.currentMode !== mode) list.push({ name: 'setMode', args: [mode] }, { name: 'setSubmode', args: [sub[mode]] });
  // switching off a device only stops its own mode: "turn off Ambiance" does not stop a running capture
  if (ask.on === false && st.currentMode === mode) list.push({ name: 'turnOff', args: [] });
  return list;
}
