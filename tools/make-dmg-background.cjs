// Draws the macOS installer (.dmg) window background: drag to Applications, and what to do the first time,
// since the app is not notarized (macOS says it "could not verify" it and only offers Done / Move to Bin).
// Light, like most installers: Finder writes the icon names in black in light mode.
// Writes desktop/build/background.png and background@2x.png (electron-builder makes the .tiff from both).
// Usage: cd desktop && npx electron ../tools/make-dmg-background.cjs
const { app, BrowserWindow } = require('electron');
const fs = require('fs');
const path = require('path');

const W = 540, H = 400; // must match build.dmg.window in desktop/package.json
const OUT = path.join(__dirname, '..', 'desktop', 'build');
const html = `<!doctype html><meta charset="utf-8"><style>
  html,body{margin:0;width:${W}px;height:${H}px;overflow:hidden;background:#f3f4f7;color:#23262d;
    font:13px -apple-system,BlinkMacSystemFont,"Helvetica Neue",sans-serif}
  .arrow{position:absolute;left:215px;top:128px;width:110px;height:4px;background:#a3a9b6;border-radius:2px}
  .arrow::after{content:"";position:absolute;right:-2px;top:-7px;border:9px solid transparent;border-left:13px solid #a3a9b6;border-right:0}
  .first{position:absolute;left:24px;right:24px;top:236px;padding:12px 16px;border-radius:10px;background:#ffffff;
    border:1px solid #dcdfe6;line-height:1.45}
  .first b{color:#b86e00}
  .fr{color:#5d6270;margin-top:6px}
</style>
<div class="arrow"></div>
<div class="first">
  <b>First launch</b>: macOS says it cannot verify AmbiVision Pro. Press <b>Done</b>, then open
  System Settings → Privacy &amp; Security and press <b>Open Anyway</b> at the bottom.
  <div class="fr"><b>Premier lancement</b> : macOS dit ne pas pouvoir vérifier l'app. Clique sur <b>Terminé</b>, puis
  Réglages Système → Confidentialité et sécurité → <b>Ouvrir quand même</b>, en bas.</div>
</div>`;

app.whenReady().then(async () => {
  const page = path.join(app.getPath('temp'), 'ambi-dmg-background.html');
  fs.writeFileSync(page, html);
  const win = new BrowserWindow({ width: W, height: H, show: false, useContentSize: true });
  await win.loadFile(page);
  win.webContents.setZoomFactor(1); // Electron remembers a zoom per page
  await new Promise((r) => setTimeout(r, 400));
  // One capture, scaled to exactly 1x and 2x whatever the screen's pixel density
  const img = await win.webContents.capturePage();
  for (const [scale, name] of [[1, 'background.png'], [2, 'background@2x.png']]) {
    const out = img.resize({ width: W * scale, height: H * scale, quality: 'best' });
    fs.writeFileSync(path.join(OUT, name), out.toPNG());
    console.log(name, out.getSize());
  }
  fs.unlinkSync(page);
  app.quit();
});
