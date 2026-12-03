// Read-only run of Echolocation's USB code against the real pedal. Sends only SI, RG, RP<n>, RP99.
const { app, BrowserWindow, session } = require("electron");
const path = require("path"), fs = require("fs");
const SRC = process.argv.find(a => a.startsWith("--src=")).slice(6);
const OUT = process.argv.find(a => a.startsWith("--out=")).slice(6);
app.whenReady().then(async () => {
  const ses = session.defaultSession;
  ses.setPermissionCheckHandler(() => true);
  ses.setDevicePermissionHandler(() => true);
  ses.on("select-serial-port", (e, list, wc, cb) => {
    e.preventDefault();
    console.log("PORTS", JSON.stringify(list.map(p => [p.portName, p.displayName, p.vendorId, p.productId])));
    const p = list.find(p => /Echolution/i.test(p.displayName)) || list.find(p => /usbmodem20114201/.test(p.portName));
    cb(p ? p.portId : "");
  });
  ses.on("will-download", (_e, item) => item.setSavePath(path.join(OUT, item.getFilename())));
  const win = new BrowserWindow({ show: false, webPreferences: { contextIsolation: true, sandbox: true } });
  const errs = []; win.webContents.on("console-message", (_e, l, m) => { if (l >= 2) errs.push(m); });
  await win.loadFile(path.join(SRC, "index.html"));
  const js = s => win.webContents.executeJavaScript(s, true);
  const wait = ms => new Promise(r => setTimeout(r, ms));
  // guard: abort if anything tries to write a preset
  await js(`(()=>{ const o=usbSend; window.usbSend=(c,...a)=>{ throw new Error("WRITE BLOCKED: "+c); }; return true; })()`);
  await js(`usbConnect()`); await wait(1500);
  console.log("CONNECT", JSON.stringify(await js(`({info:usb.info,globals:usb.globals,live:usb.live,status:usbStatus.textContent,knobs:[S.repeats,S.time,S.mix,S.speed,S.depth]})`)));
  console.log("DECODED", JSON.stringify(await js(`usbDecode(usb.live)`)));
  const t0 = Date.now(); await js(`usbBackup()`);
  for (let i = 0; i < 60 && !(await js(`!$("usbReadAll").disabled`)); i++) await wait(500);
  await wait(500);
  console.log("BACKUP", ((Date.now() - t0) / 1000).toFixed(1) + "s", JSON.stringify(await js(`({n:lib.slots.filter(s=>s.raw).length, toast:$("toast").textContent})`)));
  const lu = await js(`usb.lastUp`); await wait(3000);
  console.log("UP seen during run:", (await js(`usb.lastUp`)) > 0, "polls:", await js(`usb.polls`));
  console.log("LOG", JSON.stringify(await js(`lastLogs.slice(-8)`)));
  await js(`usbDisconnect()`); await wait(300);
  console.log("ERRORS", JSON.stringify(errs));
  app.exit(0);
});
