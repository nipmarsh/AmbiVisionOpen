// AmbiVision Pro — desktop app (Electron).
// Runs the same bridge server as "npm start" (app/server/index.js: discovery, UDP/TCP 45457, REST + SSE) inside
// the Electron main process, then shows the web remote in a window. The server also listens on the network,
// so a phone on the same Wi-Fi can still open http://<this-computer>:<port>.
import { app, BrowserWindow, Menu, shell, dialog, ipcMain } from 'electron';
import updaterPkg from 'electron-updater';
import net from 'node:net';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { createUpdater } from './updater.js';

const here = path.dirname(fileURLToPath(import.meta.url));
let win = null;
let port = 0;
let updates = null;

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
    title: 'AmbiVision Pro',
    icon: path.join(here, 'build', 'icon.png'),
    webPreferences: { contextIsolation: true, sandbox: true, nodeIntegration: false, preload: path.join(here, 'preload.cjs') },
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

/** Update IPC, answered only for the remote shown by this app (not for other pages or windows). */
function setupUpdates() {
  updates = createUpdater({
    updater: updaterPkg.autoUpdater,
    send: (state) => { if (win && !win.isDestroyed()) win.webContents.send('update:state', state); },
    openExternal: (url) => shell.openExternal(url),
    currentVersion: app.getVersion(),
    resourcesPath: process.resourcesPath,
    statePath: path.join(app.getPath('userData'), 'last-version.json'),
    packaged: app.isPackaged,
  });
  const own = (e) => !!win && e.sender === win.webContents && e.senderFrame?.url.startsWith(`http://127.0.0.1:${port}/`);
  ipcMain.handle('update:get', (e) => (own(e) ? updates.state : null));
  ipcMain.handle('update:check', (e) => (own(e) ? updates.check(true).then(() => true) : false));
  ipcMain.handle('update:install', (e) => (own(e) ? updates.install() : false));
  ipcMain.handle('update:open', (e) => (own(e) ? updates.openReleasePage() : false));
  updates.start();
}

/** "Check for updates…" from the menu: the result is shown by the remote (progress, then a message). */
function checkFromMenu() {
  if (!win) createWindow();
  updates?.check(true);
}

function menu() {
  const mac = process.platform === 'darwin';
  Menu.setApplicationMenu(Menu.buildFromTemplate([
    ...(mac ? [{ label: app.name, submenu: [
      { role: 'about' }, { label: 'Check for Updates…', click: checkFromMenu }, { type: 'separator' },
      { role: 'services' }, { type: 'separator' }, { role: 'hide' }, { role: 'hideOthers' }, { role: 'unhide' },
      { type: 'separator' }, { role: 'quit' },
    ] }] : []),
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
    ...(mac ? [] : [{ role: 'help', submenu: [{ label: 'Check for updates…', click: checkFromMenu }] }]),
  ]));
}

if (!app.requestSingleInstanceLock()) app.quit();
else {
  app.on('second-instance', () => { if (win) { if (win.isMinimized()) win.restore(); win.focus(); } });
  app.whenReady().then(async () => {
    try { await startServer(); } catch (e) {
      dialog.showErrorBox('AmbiVision Pro', `The bridge server could not start: ${e.message}`);
      app.quit(); return;
    }
    menu();
    createWindow();
    setupUpdates();
    app.on('activate', () => { if (!win) createWindow(); });
  });
  app.on('window-all-closed', () => { if (process.platform !== 'darwin') app.quit(); });
}
