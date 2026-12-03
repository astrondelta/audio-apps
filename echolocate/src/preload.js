// Bridge for the serial-port picker (see main.js). Only this is exposed to the page.
const { contextBridge, ipcRenderer } = require("electron");

contextBridge.exposeInMainWorld("echolocation", {
  onSerialPorts: (cb) => ipcRenderer.on("serial-ports", (_e, ports) => cb(ports)),
  chooseSerialPort: (portId) => ipcRenderer.send("serial-choose", portId || ""),
});
