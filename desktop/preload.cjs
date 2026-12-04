// Bridge between the remote (public/app.js, loaded from the local server) and the desktop app's updater
// (updater.js). Only the update state and four actions are exposed: nothing else of Node or Electron.
const { contextBridge, ipcRenderer } = require('electron');

contextBridge.exposeInMainWorld('ambiDesktop', {
  update: {
    get: () => ipcRenderer.invoke('update:get'),
    check: () => ipcRenderer.invoke('update:check'),
    install: () => ipcRenderer.invoke('update:install'),
    openReleasePage: () => ipcRenderer.invoke('update:open'),
    /** cb(state) on every change; returns a function that unsubscribes. */
    onState(cb) {
      const f = (_e, s) => cb(s);
      ipcRenderer.on('update:state', f);
      return () => ipcRenderer.removeListener('update:state', f);
    },
  },
});
