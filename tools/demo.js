// Starts the fake device + the server together: npm run demo
import { spawn } from 'node:child_process';
const opts = { stdio: 'inherit' };
const mock = spawn(process.execPath, ['tools/mock-device.js'], opts);
setTimeout(() => {
  const srv = spawn(process.execPath, ['server/index.js'], { ...opts, env: { ...process.env, AMBI_IP: '127.0.0.1' } });
  const stop = () => { mock.kill(); srv.kill(); process.exit(0); };
  process.on('SIGINT', stop);
  process.on('SIGTERM', stop);
}, 400);
