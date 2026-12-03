// Reads the "5" answer of the new firmware back with the web remote's parser.
// Usage: ./test_remote --dump | node roundtrip.mjs
import { existsSync } from 'node:fs';
import { fileURLToPath, pathToFileURL } from 'node:url';

// Remote parser: public/protocol.js of the repository (next to firmware/), otherwise
// $AMBI_PROTOCOL_JS (working copy of firmware/ outside the repository).
const local = fileURLToPath(new URL('../../public/protocol.js', import.meta.url));
const protoPath = process.env.AMBI_PROTOCOL_JS || local;
if (!existsSync(protoPath)) {
  console.log(`roundtrip: ${protoPath} not found (set AMBI_PROTOCOL_JS)`);
  process.exit(2);
}
const { parsePayload } = await import(pathToFileURL(protoPath).href);

let raw = '';
for await (const chunk of process.stdin) raw += chunk;
const text = raw.replace(/^AmbiVision/, '');
const { type, state } = parsePayload(text);
const fails = [];
const eq = (name, a, b) => { if (JSON.stringify(a) !== JSON.stringify(b)) fails.push(`${name}: ${JSON.stringify(a)} != ${JSON.stringify(b)}`); };
eq('type', type, 'REQUESTED_DATA');
eq('modes', [state.currentMode, state.captureMode, state.moodMode, state.audioMode], [1, 2, 2, 1]);
eq('ledsCount', state.ledsCount, { userDefined: true, left: 37, top: 67, right: 37, bottom: 69, offset: 34 });
eq('sidesBrightness', state.sidesBrightness, { left: 0, top: 0, right: 0, bottom: 0 });
eq('ledsType', state.ledsType, 'RGB');
eq('trackingPoints', state.trackingPoints, [{ x: 78, y: 322 }, { x: 173, y: 173 }, { x: 475, y: 121 }, { x: 620, y: 278 }]);
eq('orientation', state.screenOrientation, '180 deg');
eq('camera', state.cameraSettings, { gainR: -44, gainG: -21, gainB: 60, gainMin: 25, gainMax: 145 });
eq('linkQuality', state.linkQuality, 2649);
eq('networkName', state.networkName, 'Home');
eq('version', state.version, 'abc123_V.36');
eq('overall', state.overallBrightness, 80);
eq('needSystemTime', state.needSystemTime, true);
eq('hue.enabled', state.hue?.enabled, true);
eq('hue.lights', state.hue?.lights, [{ name: 'Spot salon', id: 3, from: 40, to: 45, x: 0.12, y: 0.88 }]);
eq('thresholds', state.thresholds, { on: 0, off: 0, enviroment: 0 });
eq('profiles.general', state.profiles?.general, { eyestrainOrDeadzone: 60, smoothing: 0.5, mixingRatio: 0.3, fps: 48 });
eq('magicLinkPacing', state.magicLinkPacing, undefined);
eq('syncStats', state.syncStats, { fps: 24, frameMs: 9, ageMs: 31, level: 0, packetPause: 12, camFps: 0, camProcMs: 0, camAgeMs: 0, outFps: 0 });
eq('magicLink', state.magicLink, { wifi: false, addr: '', searching: true });
eq('ssh', state.ssh, { enabled: true, passwordSet: true });
// DEBUG_LOG= {persistent} a{active} (extension): checked as soon as protocol.js reads it (state.debugLog)
if (!/ DEBUG_LOG= \{1\} a\{1\}\n/.test(text)) fails.push('DEBUG_LOG missing from the "5" answer');
if (state.debugLog !== undefined) eq('debugLog', state.debugLog, { enabled: true, active: true });
else console.log('roundtrip: DEBUG_LOG not read yet by public/protocol.js (expected state.debugLog: { enabled, active })');
if (fails.length) { console.log('roundtrip : ÉCHEC\n' + fails.join('\n')); process.exit(1); }
console.log('roundtrip: "5" answer read back by public/protocol.js without difference');
