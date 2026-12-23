// Protocol tests. Expected strings were produced by running the functions of the original app
// (wire format reference for interoperability).
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { build, frame, parsePayload, autoDistributeLeds, mergeState, WALL_COLORS, normalizeBtAddr, normalizeIPv4 } from '../public/protocol.js';

test('frame = AmbiVision prefix + payload', () => {
  assert.equal(frame(build.setMode(1)), 'AmbiVision21');
  assert.equal(frame(build.turnOff()), 'AmbiVision24');
  assert.equal(frame(build.setSubmode(3)), 'AmbiVision33');
  assert.equal(frame(build.getAllSettings()), 'AmbiVision5');
});

test('commands identical to the original app', () => {
  assert.equal(build.setColor({ r: 10, g: 20, b: 30 }), '1R{10} G{20} B{30}\n');
  assert.equal(build.sidesBrightness({ left: -2, top: 3, right: 0, bottom: 10 }), '4 BRIGHTNESS= l{40}\n t{65}\n r{50}\n b{100}\n');
  assert.equal(build.ledsCount({ userDefined: true, left: 20, top: 35, right: 20, bottom: 33, offset: 16 }), '4 LEDS_COUNT= u{1} l{20} t{35} r{20} b{33} o{16}\n');
  assert.equal(build.thresholds({ off: -3, on: 2, enviroment: 5 }), '4 THRESH_OFF= {35}\n THRESH_ON= {60}\n THRESH_LIGHT= {75}\n');
  assert.equal(
    build.misc({ nightLight: true, workOnlyInNight: false, applyAutomationToAll: true, switchToMood: false }),
    '4 NIGHT_LIGHT= {1}\n STANDBY_IN_DAYLIGHT= {0}\n APPLY_AUTOMATION_TO_ALL= {1}\n SWITCH_TO_MOOD= {0}\n',
  );
  assert.equal(
    build.profile('general', { eyestrainOrDeadzone: 125, mixingRatio: 0.5, smoothing: 0.2, fps: 30 }),
    '4 GENERAL_PR_EYESTRAIN_DEADZONE={125}\n GENERAL_PR_SMOOTHING={6}\n GENERAL_PR_MIX_RATIO={50}\n GENERAL_PR_FPS={30}\n',
  );
  assert.equal(
    build.profile('user', { eyestrainOrDeadzone: 110, mixingRatio: 0.37, smoothing: 0.3, fps: 50 }),
    '4 USER_PR_EYESTRAIN_DEADZONE={110}\n USER_PR_SMOOTHING={9}\n USER_PR_MIX_RATIO={37}\n USER_PR_FPS={50}\n',
  );
  assert.equal(
    build.captureAreas({ sidesOffset: 0.05, sidesWidth: 0.12, topBottomOffset: 0.03, topBottomWidth: 0.1 }),
    '4 CAPTURE_AREAS= Q{5} W{12} E{3} R{10}\n',
  );
  assert.equal(
    build.cameraGains({ gainMin: 5, gainMax: 250, gainR: 1, gainG: -3, gainB: 4 }),
    '4 CAMERA_EXPERIMENTAL= r{101} g{97} b{104} l{5} h{250}\n',
  );
  assert.equal(build.cameraHd(true), '4 CAMERA_HD={1}\n');
  assert.equal(parsePayload('4 CAMERA_HD={0}\n').state.cameraHd, false);
  assert.equal(build.lensDistortion(-0.123), '4 LENS_DISTORTION= k{877}\n');
  assert.equal(build.calibDone(3), '4 CALIB_DONE= {3}\n');
  { const st = parsePayload('5 CALIBRATION= a{1} s{exposure} {40} c{0} w{1}\n CALIBRATION_ASK= {Show the grey pattern}\n CALIBRATION_LOG= {l1|l2}\n ZONE_GAINS= l{96}{106}{99} t{93}{103}{105} r{88}{111}{104} b{94}{104}{103}\n').state;
    assert.deepEqual(st.calibration, { active: true, step: 'exposure', pct: 40, code: 0, waiting: true });
    assert.equal(st.calibrationAsk, 'Show the grey pattern');
    assert.deepEqual(st.calibrationLog, ['l1', 'l2']);
    assert.deepEqual(st.zoneGains.r, [88, 111, 104]); }
  assert.equal(parsePayload('4 CALIB_DONE= {5}\n').state.calibDone, 5);
  assert.equal(build.zoneGains({ l: [100, 100, 100], t: [83, 111, 111], r: [100, 100, 100], b: [117, 117, 78] }), '4 ZONE_GAINS= l{100}{100}{100} t{83}{111}{111} r{100}{100}{100} b{117}{117}{78}\n');
  assert.equal(parsePayload('4 LENS_DISTORTION= k{877}\n').state.lensK, -0.123);
  assert.equal(build.lensDistortion({ k: -0.815, cx: 337.6, cy: 255.7 }), '4 LENS_DISTORTION= k{185} x{3376} y{2557}\n');
  assert.deepEqual(parsePayload('4 LENS_DISTORTION= k{185} x{3376} y{2557}\n').state.lens, { k: -0.815, cx: 337.6, cy: 255.7 });
  assert.deepEqual(parsePayload('4 LENS_DISTORTION= k{877}\n').state.lens, { k: -0.123, cx: 320, cy: 240 }); // older device
  assert.equal(build.wledOutput({ hold: 0.8 }), '4 WLED_OUTPUT= h{80}\n');
  assert.equal(build.wledOutput({ hold: 9 }), '4 WLED_OUTPUT= h{200}\n');
  assert.deepEqual(parsePayload('5\n WLED_OUTPUT= h{120}\n').state.wledOutput, { hold: 1.2 });
  assert.equal(build.ledSmooth({ light: 71, colour: 143 }), '4 LED_SMOOTH= l{71} c{143}\n');
  assert.equal(build.ledSmooth({ light: -5, colour: 900 }), '4 LED_SMOOTH= l{0} c{500}\n');
  assert.deepEqual(parsePayload('5\n LED_SMOOTH= l{0} c{200}\n').state.ledSmooth, { light: 0, colour: 200 });
  assert.equal(parsePayload('5\n LED_WHITE= k{6600}\n').state.ledSmooth, undefined);
  assert.equal(build.motionStandby({ threshold: 5, idleSeconds: 90 }), '4 MOTION_STANDBY= t{5} s{90} a{1} m{15}\n');
  assert.deepEqual(parsePayload('4 MOTION_STANDBY= t{5} s{90}\n').state.motionStandby, { threshold: 5, idleSeconds: 90 });
  assert.equal(build.motionStandby({ threshold: 3, idleSeconds: 60, adapt: false, margin: 1 }), '4 MOTION_STANDBY= t{3} s{60} a{0} m{10}\n');
  assert.deepEqual(parsePayload('4 MOTION_STANDBY= t{4} s{60} a{1} m{25}\n').state.motionStandby, { threshold: 4, idleSeconds: 60, adapt: true, margin: 2.5 });
  const live = parsePayload('4 MOTION_LIVE= m{412} f{409} t{559} a{1} g{250}\n').state.motionLive;
  assert.deepEqual({ ...live, at: 0 }, { m: 4.12, floor: 4.09, threshold: 5.59, active: true, gain: 250, at: 0 });
  assert.equal(build.screenOrientation(2), '4 TRACKING_POINTS=J{3}\n'); // 180°
  assert.equal(build.hueBrightness(0.42), '4 HUE_BRIGHT_VAL= {42}\n');
  assert.equal(build.hueEyestrain(0.5), '4 HUE_DEAD_VAL= {73}\n');
  assert.equal(build.hueSmoothing(0.33), '4 HUE_SMOOTHING_VAL= {7}\n');
  assert.equal(build.overallBrightness(73), '4 OVERALL_BRIGHTNESS={73} \n');
  assert.equal(build.connectionProp('"MaBox"', ' secret123 '), '4 CONNECTION_PROP={MaBox}{secret123} \n');
});

test('corners: last point as D{x} V{y}', () => {
  assert.equal(
    build.trackingPoints([{ x: 10, y: 460 }, { x: 10, y: 10 }, { x: 620, y: 10 }, { x: 620, y: 460 }]),
    '4 TRACKING_POINTS=A{10} Z{460} B{10} Y{10} C{620} X{10} D{620} V{460}\n',
  );
});

test('wall colour presets', () => {
  assert.equal(WALL_COLORS.length, 18);
  const red = WALL_COLORS[4];
  assert.equal(build.gammas(red.gammas), '4 GAMMAS=r{130} g{95} b{95}\n');
  assert.equal(build.scale(red.scale), '4 SCALE=r{150} g{255} b{255}\n');
});

test('automatic LED distribution', () => {
  assert.deepEqual(autoDistributeLeds(108, true), { userDefined: true, left: 19, right: 19, top: 34, bottom: 36, offset: 18 });
  const r = autoDistributeLeds(150, false);
  assert.equal(r.left + r.right + r.top + r.bottom, 150);
});

test('parsing: presence answer', () => {
  const p = parsePayload('AmbiVision(PRO_2.4.1)');
  assert.equal(p.type, 'PING');
  assert.equal(p.name, 'PRO_2.4.1');
  assert.equal(p.magicLink, null);
  const on = parsePayload('AmbiVision(ambivision) MagicLink(1234v18)\n');
  assert.equal(on.name, 'ambivision');
  assert.deepEqual(on.magicLink, { connected: true, id: 1234, firmware: 18 });
  assert.deepEqual(parsePayload('AmbiVision(ambivision) MagicLink not found\n').magicLink, { connected: false });
});

test('parsing: settings sent back by the device', () => {
  const txt = [
    'CURRENT_MODES=1324',
    'OVERALL_BRIGHTNESS={80}',
    'LEDS_COUNT= u{1} l{20} t{35} r{20} b{33} o{16}',
    'BRIGHTNESS= l{40} t{65} r{50} b{100}',
    'LEDS_TYPE={1}',
    'THRESH_ON= {60}',
    'GENERAL_PR_SMOOTHING={6}',
    'TRACKING_POINTS=J{3} A{10} Z{10} B{620} Y{10} C{620} X{460} D{10} V{460}',
    'SCREEN_TYPE={2}',
    'NETWORK_NAME={MaBox}',
    'HUE_ENABLED={1}',
  ].join('\n');
  const { type, state } = parsePayload(txt);
  assert.equal(type, 'REQUESTED_DATA');
  assert.equal(state.currentMode, 1);
  assert.equal(state.moodMode, 2);
  assert.equal(state.overallBrightness, 80);
  assert.deepEqual(state.ledsCount, { userDefined: true, left: 20, top: 35, right: 20, bottom: 33, offset: 16 });
  assert.deepEqual(state.sidesBrightness, { left: -2, top: 3, right: 0, bottom: 10 });
  assert.equal(state.ledsType, 'RGBW');
  assert.equal(state.thresholds.on, 2);
  assert.equal(state.profiles.general.smoothing, 0.2);
  assert.equal(state.screenOrientation, '180 deg');
  assert.equal(state.trackingPoints[2].x, 620);
  assert.equal(state.screenType, 'projector');
  assert.equal(state.networkName, 'MaBox');
  assert.equal(state.hue.enabled, true);
});

test('state merge', () => {
  const s = mergeState({ a: { x: 1 } }, { a: { y: 2 }, b: 3 });
  assert.deepEqual(s, { a: { x: 1, y: 2 }, b: 3 });
});

test('Hue: light placement', async () => {
  const { hueRangeFromPosition } = await import('../public/protocol.js');
  assert.equal(
    build.hueLights([{ name: 'Spot', id: 3, from: 70, to: 75, x: 0.912, y: 0.5 }]),
    '4HUE_LIGHTS=h{Spot}{3}{70}{75}{912}{500}\n',
  );
  // Light to the right of the screen: angle 90° -> 25 % -> segment 73..78 (inverted scale)
  assert.deepEqual(hueRangeFromPosition(300, 150, 200, 150), { from: 72, to: 77 });
  const { state } = parsePayload('HUE_ENABLED={1}\nHUE_LIGHTS=h{Living room spot}{3}{72}{77}{912}{500}\nh{Play}{7}{0}{0}\nLINK_QUALITY={3}\n');
  assert.equal(state.hue.lights.length, 2);
  assert.deepEqual(state.hue.lights[0], { name: 'Living room spot', id: 3, from: 72, to: 77, x: 0.912, y: 0.5 });
  assert.equal(state.linkQuality, 3);
});

test('SSH: password validated, state read back', () => {
  assert.equal(build.sshPassword('abcd1234!'), '4 SSH_PASSWORD={abcd1234!} \n');
  assert.equal(build.sshPassword('abcd1234!', 'ancien123'), '4 SSH_PASSWORD={abcd1234!}{ancien123} \n');
  for (const bad of ['short', 'with space1', 'bra{ce}s1', 'é'.repeat(9), 'x'.repeat(65)]) assert.throws(() => build.sshPassword(bad));
  const p = parsePayload('4 SSH_ENABLED={1} \n SSH_PASSWORD_SET={0} \n');
  assert.deepEqual(p.state.ssh, { enabled: true, passwordSet: false });
});

test('MagicLink: sync statistics (original pacing only, no pacing setting)', () => {
  assert.equal(build.magicLinkPacing, undefined);
  const p = parsePayload('4 MAGIC_LINK_PACING={1} \n SYNC_STATS= m{31}{12}{22}{0}{8} c{15}{13}{0}{15} \n');
  assert.equal(p.state.magicLinkPacing, undefined);
  assert.deepEqual(p.state.syncStats, { fps: 31, frameMs: 12, ageMs: 22, level: 0, packetPause: 8, camFps: 15, camProcMs: 1.3, camAgeMs: 0, outFps: 15 });
});

test('Detailed log: DEBUG_LOG', () => {
  assert.equal(build.debugLog(true), '4 DEBUG_LOG={1} \n');
  assert.deepEqual(parsePayload('4 DEBUG_LOG= {0} a{1}\n').state.debugLog, { enabled: false, active: true });
});

test('Firmware calibration: CALIBRATE= sent, CALIBRATION= read back', () => {
  assert.equal(frame(build.calibrate('camera')), 'AmbiVision4CALIBRATE={camera}');
  assert.equal(frame(build.calibrate('undo')), 'AmbiVision4CALIBRATE={undo}');
  const { state } = parsePayload('4 CALIBRATION= a{1} s{camera} {40} c{0}\n');
  assert.deepEqual(state.calibration, { active: true, step: 'camera', pct: 40, code: 0, waiting: false });
});

test('sealed Wi-Fi credentials: WIFI_SEAL parsed, CONNECTION_SEALED built, firmware vector reproduced', async () => {
  const { sealWifi } = await import('../public/seal.js');
  const key = '59c3c610fb7bfa60ec863811d1035b4633f9f1a3492a87272371ee6fd4d28c39';
  assert.equal(parsePayload(`4 SSH_PASSWORD_SET= {0}\n WIFI_SEAL= {${key.toUpperCase()}}\n`).state.wifiSeal, key);
  assert.equal(parsePayload('4 WIFI_SEAL= {abc}\n').state.wifiSeal, undefined);
  // same vector as firmware/tests/test_seal.cpp (fixed remote key and IV)
  const priv = Buffer.from('302e020100300506032b656e04220420' + '20f1e2d3c4b5a6978877665544332211ffeeddccbbaa99887766554433221140', 'hex');
  const r = await sealWifi(key, 'Livebox-é', 'mot de passe très secret', { priv, iv: new Uint8Array(12).fill(9) });
  assert.equal(r.pub, '3394c52a3cacca832d9f6daee3e186f7a196ac1049b3e75daeffa8f99bd8550b');
  assert.equal(r.data, '3e9a88916c1a236cf189286b1b2c1cba95ab42978759c9473bc906bd51666ac926cbc586650ee0a58118912545b7176826e7a7be');
  assert.equal(build.connectionSealed(r), `4 CONNECTION_SEALED={${r.pub}}{${r.iv}}{${r.data}} \n`);
  // random keys: two seals of the same credentials differ
  const a = await sealWifi(key, 'x', 'y'), b = await sealWifi(key, 'x', 'y');
  assert.notEqual(a.data, b.data);
  await assert.rejects(sealWifi('nope', 'x', 'y'));
  await assert.rejects(sealWifi(key, 'S'.repeat(33), 'y'));
});

test('NetClient: a device that moves to another address is listed once', async () => {
  const { NetClient } = await import('../public/net-client.js');
  class C extends NetClient { udpSend() {} interfaces() { return []; } }
  const c = new C({ ip: '10.42.0.1' });
  c.onMessage('AmbiVision(eec995_V.36L)', '10.42.0.1', 'udp');
  c.onMessage('AmbiVision(other_V.36L)', '192.168.1.7', 'udp');
  c.onMessage('AmbiVision(eec995_V.36L)', '192.168.1.2', 'udp');
  assert.deepEqual([...c.devices.keys()].sort(), ['192.168.1.2', '192.168.1.7']);
});

test('NetClient: a refused broadcast means the system blocks the local network, until a datagram arrives', async () => {
  const { NetClient } = await import('../public/net-client.js');
  class C extends NetClient { udpSend() {} interfaces() { return []; } }
  const c = new C({ ip: '192.168.1.2' });
  const err = Object.assign(new Error('send EHOSTUNREACH'), { code: 'EHOSTUNREACH' });
  c.noteSendError('192.168.1.2', err); // a single device not answering ARP (box off): not a block
  assert.equal(c.snapshot().blocked, false);
  c.noteSendError('192.168.1.255', Object.assign(new Error('x'), { code: 'ENETDOWN' })); // other errors: no
  assert.equal(c.snapshot().blocked, false);
  c.noteSendError('255.255.255.255', err);
  assert.equal(c.snapshot().blocked, true);
  c.onMessage('AmbiVision(eec995_V.36L)', '192.168.1.2', 'udp');
  assert.equal(c.snapshot().blocked, false);
});

test('BUILD line of the "5" answer', () => {
  assert.equal(parsePayload('4 VERSION= {eec995_V.36L}\n BUILD= {102}\n').state.build, 102);
  assert.equal(parsePayload('4 VERSION= {eec995_V.36L}\n').state.build, undefined);
});

test('SSH_PASSWORD_RESULT: counter and code of the last SSH password request', () => {
  const st = parsePayload('4 SSH_ENABLED= {1}\n SSH_PASSWORD_SET= {1}\n SSH_PASSWORD_RESULT= {3}{5}\n').state;
  assert.deepEqual(st.ssh, { enabled: true, passwordSet: true, result: { seq: 3, code: 5 } });
  assert.equal(parsePayload('4 SSH_PASSWORD_SET= {0}\n').state.ssh.result, undefined);
});

test('NetClient.sendConfirmed: counts the "Ok" answers; reads (5, 9) expect none', async () => {
  const { NetClient } = await import('../public/net-client.js');
  class C extends NetClient {
    udpSend(text) { if (this.answer && !/^AmbiVision(5|9)/.test(text)) setTimeout(() => this.onMessage('AmbiVisionOk\n', this.ip, 'udp'), 5); }
    interfaces() { return []; }
  }
  const c = new C({ ip: '10.0.0.9' });
  c.answer = true;
  const r = await c.sendConfirmed([build.setMode(1), build.getAllSettings(), build.calibResult()], 500);
  assert.deepEqual([r.acked, r.expected], [1, 1]);
  c.answer = false;
  const r2 = await c.sendConfirmed([build.setMode(1)], 100);
  assert.deepEqual([r2.acked, r2.expected], [0, 1]);
  const r3 = await c.sendConfirmed([build.getAllSettings()], 100);
  assert.deepEqual([r3.acked, r3.expected], [0, 0]);
});

test('countAcks: the firmware answer "AmbiVisionOk", several in one TCP chunk', async () => {
  const { countAcks } = await import('../public/protocol.js');
  assert.equal(countAcks('AmbiVisionOk\n'), 1);
  assert.equal(countAcks('AmbiVisionOk\nAmbiVisionOk\n'), 2);
  assert.equal(countAcks('AmbiVision4 NETWORK_NAME= {Okapi}\nAmbiVisionOk\n'), 1);
  assert.equal(countAcks('Ok'), 1);
  assert.equal(countAcks('AmbiVision4 NETWORK_NAME= {Ok}\n'), 0);
  assert.equal(parsePayload('AmbiVisionOk\n').type, 'CONFIRMATION');
});

test('WLED strip white balance: LED_WHITE= k{K}', () => {
  assert.equal(parsePayload('5 LED_WHITE= k{5200}\n').state.ledWhite, 5200);
  // gains measured by the box (CALIBRATE={strip}), line written by the firmware (tests/test_remote.cpp)
  const st = parsePayload('5 LED_WHITE= k{2000} r{100} g{76} b{15}\n').state;
  assert.equal(st.ledWhite, 2000);
  assert.deepEqual(st.ledGains, { r: 100, g: 76, b: 15 });
  assert.equal(build.calibrate('strip'), '4CALIBRATE={strip}');
  assert.equal(parsePayload('5 MAGIC_LINK_WIFI= {0}\n').state.ledWhite, undefined); // firmware without it
  assert.equal(build.ledWhite(5234), '4 LED_WHITE= k{5200}\n'); // steps of 100 K, 2000..8000
  assert.equal(build.ledWhite(900), '4 LED_WHITE= k{2000}\n');
  assert.equal(build.ledWhite(20000), '4 LED_WHITE= k{8000}\n');
  assert.throws(() => build.ledWhite(NaN));
  // test pattern served by the device
  assert.equal(build.mire(10), '4 MIRE= {10}\n');
  assert.equal(build.mire(30), '4 MIRE= {11}\n');
  assert.throws(() => build.mire('x'));
  assert.deepEqual(parsePayload('5 MIRE= {2} p{8080}\n').state.mire, { c: 2, port: 8080 });
  assert.equal(parsePayload('5 LED_WHITE= k{3000}\n').state.mire, undefined);
});

test('test pattern on a Cast device: request, search, choice, report', () => {
  assert.equal(build.mireWant(true), '4 MIRE_WANT= {1}\n');
  assert.equal(build.mireWant(false), '4 MIRE_WANT= {0}\n');
  assert.equal(build.mireWant('renew'), '4 MIRE_WANT= {2}\n');
  assert.equal(build.castScan(), '4 CAST_SCAN={}\n');
  assert.equal(build.castDevice('0a-F9'), '4 CAST_DEVICE= {0a-F9}\n');
  assert.equal(build.castDevice(''), '4 CAST_DEVICE= {}\n');
  assert.throws(() => build.castDevice('a}b'));
  const { state } = parsePayload('5 MIRE= {2} p{8080} a{7}\n CAST= d{ab} n{Salon (1)} s{shown} q{7} e{}\n CAST_FOUND= s{0} d{ab|Salon|Google TV} d{cd|T\xe9l\xe9|}\n');
  assert.deepEqual(state.mire, { c: 2, port: 8080, seq: 7 });
  assert.deepEqual(state.cast, { id: 'ab', name: 'Salon (1)', state: 'shown', shown: 7, error: '' });
  assert.deepEqual(state.castFound, { scanning: false, devices: [{ id: 'ab', name: 'Salon', model: 'Google TV' }, { id: 'cd', name: 'T\xe9l\xe9', model: '' }] });
  // no web remote running on the box: said so, instead of keeping the last report
  assert.equal(parsePayload('5 MIRE= {2} p{8080} a{8}\n').state.cast, null);
  assert.equal(parsePayload('5 MIRE= {2} p{8080}\n').state.cast, undefined);
  // tint: green (-50) .. magenta (+50), clamped, sent with the temperature; read back
  assert.equal(build.ledWhite(4000, 12.4), '4 LED_WHITE= k{4000} t{12}\n');
  assert.equal(build.ledWhite(4000, -80), '4 LED_WHITE= k{4000} t{-50}\n');
  assert.throws(() => build.ledWhite(4000, NaN));
  assert.equal(parsePayload('5 LED_WHITE= k{3000} t{-15} r{100} g{100} b{100}\n').state.ledTint, -15);
});

test('WLED search: WLED_SCAN and WLED_FOUND', () => {
  assert.equal(build.wledScan(), '4 WLED_SCAN={}\n');
  assert.deepEqual(parsePayload('5 WLED_FOUND= s{1}\n').state.wledFound, { scanning: true, devices: [] });
  // line written by the firmware (tests/test_remote.cpp)
  assert.deepEqual(parsePayload('5 WLED_FOUND= s{0} d{192.168.1.18|Salon TV x|421|a1b2c3d4e5f6} d{192.168.1.40|Bureau|60|112233445566}\n').state.wledFound, {
    scanning: false,
    devices: [
      { ip: '192.168.1.18', name: 'Salon TV x', leds: 421, mac: 'a1b2c3d4e5f6' },
      { ip: '192.168.1.40', name: 'Bureau', leds: 60, mac: '112233445566' },
    ],
  });
  // picked from the list: the MAC goes with the address (the box follows it when DHCP moves it)
  assert.equal(build.wled(true, '192.168.1.18', 'a1b2c3d4e5f6'), '4 WLED= e{1} a{192.168.1.18} m{a1b2c3d4e5f6}\n');
  // a phone's numeric keypad may only have a comma
  assert.equal(normalizeIPv4('192,168,1,18'), '192.168.1.18');
  assert.equal(build.wled(true, ' 192,168,1,50 '), '4 WLED= e{1} a{192.168.1.50}\n');
});

test('WLED output: WLED= line of "5" and sending', () => {
  // Line written by the firmware (tests/test_remote.cpp, same text)
  assert.deepEqual(parsePayload('5 WLED= e{1} a{192.168.1.50} o{1} n{670} v{0.15.3}\n').state.wled,
    { enabled: true, addr: '192.168.1.50', online: true, leds: 670, version: '0.15.3' });
  assert.deepEqual(parsePayload('5 WLED= e{0} a{} o{0} n{0} v{}\n').state.wled,
    { enabled: false, addr: '', online: false, leds: 0, version: '' });
  // Firmware without WLED: no state
  assert.equal(parsePayload('5 MAGIC_LINK_WIFI= {0}\n').state.wled, undefined);
  // Sending: strict IPv4 (trimmed); switching back to the MagicLink keeps the address
  assert.equal(build.wled(true, ' 192.168.1.50 '), '4 WLED= e{1} a{192.168.1.50}\n');
  assert.equal(build.wled(false), '4 WLED= e{0}\n');
  for (const bad of ['', 'wled.local', '192.168.1', '192.168.1.256', '1.2.3.4}{x', '01.2.3.4.5']) {
    assert.equal(normalizeIPv4(bad), null);
    assert.throws(() => build.wled(true, bad));
  }
});

test('MagicLink: controller address (state of "5", address entered by hand)', () => {
  // Address known
  assert.deepEqual(parsePayload('5 MAGIC_LINK_WIFI= {0}\n MAGIC_LINK_ADDR= {98:D3:31:F5:2A:10}\n').state.magicLink,
    { wifi: false, addr: '98:D3:31:F5:2A:10', searching: false });
  // No address: the device searches for its controller
  assert.deepEqual(parsePayload('5 MAGIC_LINK_WIFI= {0}\n MAGIC_LINK_ADDR= {} s{1}\n').state.magicLink,
    { wifi: false, addr: '', searching: true });
  // Older firmware: no s{}, empty address = not searching
  assert.deepEqual(parsePayload('5 MAGIC_LINK_ADDR= {}\n').state.magicLink, { addr: '', searching: false });
  assert.equal(parsePayload('5 MAGIC_LINK_WIFI= {1}\n').state.magicLink.wifi, true);
  // Sending: normalised (upper case, ':' separators), '' forgets the address, anything else refused
  assert.equal(build.magicLinkAddr(' 98-d3-31-f5-2a-10 '), '4 MAGIC_LINK_ADDR={98:D3:31:F5:2A:10} \n');
  assert.equal(build.magicLinkAddr(''), '4 MAGIC_LINK_ADDR={} \n');
  for (const bad of ['98:D3:31:F5:2A', '98:D3:31:F5:2A:1G', '98D331F52A10', '98:D3:31:F5:2A:10}{x']) {
    assert.equal(normalizeBtAddr(bad), null);
    assert.throws(() => build.magicLinkAddr(bad));
  }
});

test('MATTER: bridge state, the pairing code keeps its leading zeros', () => {
  const st = parsePayload('5 MATTER= r{1} p{0} f{0} m{00447716094} q{MT:Y.K90AFN003RO456L00}\n').state;
  assert.deepEqual(st.matter, { running: true, paired: false, fabrics: 0, code: '00447716094', qr: 'MT:Y.K90AFN003RO456L00' });
  assert.equal(parsePayload('5 MATTER= r{0} p{0} f{0} m{}\n').state.matter.running, false);
});

test('Hue: the picture zone of a light (same values as firmware/tests/test_hue_zone.cpp)', async () => {
  const { hueZoneFromPosition } = await import('../public/protocol.js');
  const near = (z, x, y) => assert.ok(Math.abs(z.x - x) < 0.002 && Math.abs(z.y - y) < 0.002, JSON.stringify(z));
  near(hueZoneFromPosition(0.5, 0.407), 0.333, 0.251);
  near(hueZoneFromPosition(0.02, 0.02), 0.04, 0.04);
  near(hueZoneFromPosition(0.99, 0.84), 0.627, 0.46);
  near(hueZoneFromPosition(0.5, 0.407, 0.6, 0.2), 0.2, 0.401);
  near(hueZoneFromPosition(0.02, 0.02, 1, 0.001), 0.04, 0.04);
});

test('Hue: size of a zone, sent and read back', async () => {
  assert.match(build.hueLights([{ name: 'A', id: 3, from: 1, to: 6, x: 0.5, y: 0.4, w: 0.25, h: 0.7 }]), /h\{A\}\{3\}\{1\}\{6\}\{500\}\{400\}\{250\}\{700\}\n$/);
  const { state } = parsePayload('HUE_LIGHTS=h{A}{3}{1}{6}{500}{400}{250}{700}\nh{B}{4}{1}{6}{500}{400}{0}{0}\n');
  assert.deepEqual([state.hue.lights[0].w, state.hue.lights[0].h, state.hue.lights[1].w], [0.25, 0.7, undefined]);
});
