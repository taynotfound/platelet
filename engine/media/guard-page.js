// Runs ahead of every page and frame, apart from it, and puts ../guard.js into the page's own world.
'use strict';
const { contextBridge, ipcRenderer } = require('electron');
const how = ipcRenderer.sendSync('guard');
if (how?.script && (how.level || how.gpc)) try {
    contextBridge.executeInMainWorld({ func: (0, eval)(how.script), args: [how.seed, how.level, how.gpc] });
} catch (e) { console.warn(String(e)); }
