// AmbiVision Remote — desktop app (Electron).
// Runs the same bridge server as "npm start" (app/server/index.js: discovery, UDP/TCP 45457, REST + SSE) inside
// the Electron main process, then shows the web remote in a window. The server also listens on the network,
// so a phone on the same Wi-Fi can still open http://<this-computer>:<port>.
import { app, BrowserWindow, Menu, shell, dialog } from 'electron';
import net from 'node:net';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
let win = null;
let port = 0;

/** First free port starting at `from` (8080 by default, like the server). */
function freePort(from, host) {
  return new Promise((resolve, reject) => {
    const s = net.createServer();
    s.once('error', (e) => (e.code === 'EADDRINUSE' && from < 8100 ? freePort(from + 1, host).then(resolve, reject) : reject(e)));
    s.once('listening', () => s.close(() => resolve(from)));
    s.listen(from, host);
  });
}

async function startServer() {
  port = await freePort(Number(process.env.PORT) || 8080, '0.0.0.0');
  process.env.PORT = String(port);
  process.env.HOST ??= '0.0.0.0';
  process.env.AMBI_DATA ??= app.getPath('userData'); // last box IP etc., outside the (read-only) app bundle
  await import(pathToFileURL(path.join(here, 'app', 'server', 'index.js')).href);
}

function createWindow() {
  win = new BrowserWindow({
    width: 480, height: 900, minWidth: 360, minHeight: 600,
    backgroundColor: '#0b0d14',
    title: 'AmbiVision Remote',
    icon: path.join(here, 'build', 'icon.png'),
    webPreferences: { contextIsolation: true, sandbox: true, nodeIntegration: false },
  });
  win.loadURL(`http://127.0.0.1:${port}/`);
  // Links to other sites (docs, test pattern in a new window…) open in the default browser, except the
  // local test pattern which gets its own window (to drag onto the projector screen)
  win.webContents.setWindowOpenHandler(({ url }) => {
    if (url.startsWith(`http://127.0.0.1:${port}/`)) return { action: 'allow', overrideBrowserWindowOptions: { width: 960, height: 540, backgroundColor: '#000' } };
    shell.openExternal(url);
    return { action: 'deny' };
  });
  win.on('closed', () => { win = null; });
}

function menu() {
  const mac = process.platform === 'darwin';
  Menu.setApplicationMenu(Menu.buildFromTemplate([
    ...(mac ? [{ role: 'appMenu' }] : []),
    { label: 'File', submenu: [
      { label: 'Open in browser', click: () => shell.openExternal(`http://127.0.0.1:${port}/`) },
      { label: 'Phone address…', click: () => {
        const ips = Object.values(os.networkInterfaces()).flat().filter((i) => i && i.family === 'IPv4' && !i.internal).map((i) => `http://${i.address}:${port}`);
        dialog.showMessageBox({ message: 'Open this address on a phone on the same Wi-Fi:', detail: ips.join('\n') || 'no network' });
      } },
      { type: 'separator' }, mac ? { role: 'close' } : { role: 'quit' },
    ] },
    { role: 'editMenu' },
    { label: 'View', submenu: [{ role: 'reload' }, { role: 'toggleDevTools' }, { type: 'separator' }, { role: 'resetZoom' }, { role: 'zoomIn' }, { role: 'zoomOut' }, { role: 'togglefullscreen' }] },
    { role: 'windowMenu' },
  ]));
}

if (!app.requestSingleInstanceLock()) app.quit();
else {
  app.on('second-instance', () => { if (win) { if (win.isMinimized()) win.restore(); win.focus(); } });
  app.whenReady().then(async () => {
    try { await startServer(); } catch (e) {
      dialog.showErrorBox('AmbiVision Remote', `The bridge server could not start: ${e.message}`);
      app.quit(); return;
    }
    menu();
    createWindow();
    app.on('activate', () => { if (!win) createWindow(); });
  });
  app.on('window-all-closed', () => { if (process.platform !== 'darwin') app.quit(); });
}
