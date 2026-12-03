// Electron shell for Echolocation, a preset editor for the Pigtronix Echolution 2.
// The editor itself is index.html (Web MIDI + Web Serial). This file grants the
// MIDI and serial permissions, lets the page choose a serial port, and gives
// it a native window and menu.
const { app, BrowserWindow, session, Menu, shell, ipcMain } = require("electron");
const path = require("path");
const fs = require("fs");

// The app used to be called "Echolocate" and before that "Echolution 2 Editor". Carry the
// saved library (localStorage lives in userData) over to the new name on first launch,
// taking the most recent earlier name that has data.
function migrateUserData() {
  const now = app.getPath("userData");
  if (fs.existsSync(now)) return;
  for (const name of ["Echolocate", "Echolution 2 Editor"]) {
    const old = path.join(app.getPath("appData"), name);
    try {
      if (fs.existsSync(old)) { fs.cpSync(old, now, { recursive: true }); return; }
    } catch (e) {
      console.error("userData migration failed:", e);
    }
  }
}
migrateUserData();

function createWindow() {
  const win = new BrowserWindow({
    width: 1340,
    height: 940,
    minWidth: 1100,
    minHeight: 700,
    backgroundColor: "#141518",
    title: "Echolocation",
    webPreferences: {
      contextIsolation: true,
      sandbox: true,
      preload: path.join(__dirname, "preload.js"),
    },
  });
  win.loadFile(path.join(__dirname, "index.html"));
  win.webContents.setWindowOpenHandler(({ url }) => {
    shell.openExternal(url);
    return { action: "deny" };
  });
}

// navigator.serial.requestPort() in Electron has no built-in chooser. Hand the
// port list to the page, which shows its own picker and answers on "serial-choose".
let pendingPortPick = null;
function setupSerial(ses) {
  ses.on("select-serial-port", (event, portList, webContents, callback) => {
    event.preventDefault();
    if (pendingPortPick) pendingPortPick("");
    pendingPortPick = callback;
    const ports = portList.map((p) => ({
      portId: p.portId,
      portName: p.portName || "",
      displayName: p.displayName || "",
      vendorId: p.vendorId || "",
      productId: p.productId || "",
    }));
    webContents.send("serial-ports", ports);
  });
  ipcMain.on("serial-choose", (_e, portId) => {
    const cb = pendingPortPick;
    pendingPortPick = null;
    if (cb) cb(portId || "");
  });
  ses.setDevicePermissionHandler((d) => d.deviceType === "serial");
}

app.whenReady().then(() => {
  const ses = session.defaultSession;
  const allow = (p) => p === "midi" || p === "midiSysex" || p === "serial";
  ses.setPermissionRequestHandler((_wc, perm, cb) => cb(allow(perm)));
  ses.setPermissionCheckHandler((_wc, perm) => allow(perm));
  setupSerial(ses);

  const isMac = process.platform === "darwin";
  Menu.setApplicationMenu(
    Menu.buildFromTemplate([
      ...(isMac ? [{ role: "appMenu" }] : []),
      { role: "fileMenu" },
      { role: "editMenu" },
      { role: "viewMenu" },
      { role: "windowMenu" },
    ])
  );

  createWindow();
  app.on("activate", () => {
    if (BrowserWindow.getAllWindows().length === 0) createWindow();
  });
});

app.on("window-all-closed", () => {
  if (process.platform !== "darwin") app.quit();
});
