// Which sites a page may speak for in the engine for calls. Run by that engine: electron domains_test.js
'use strict';
const { app } = require('electron'), { speaks_for } = require('../../media/passkeys.js');
app.disableHardwareAcceleration();
app.setPath('userData', require('fs').mkdtempSync(require('path').join(require('os').tmpdir(), 'domains-')));
app.whenReady().then(async () => {
    let bad = 0;
    for (const [host, site, may] of [
        ['example.com', 'example.com', true], ['login.example.com', 'example.com', true], ['a.b.example.co.uk', 'example.co.uk', true], ['me.github.io', 'me.github.io', true], ['a.me.github.io', 'me.github.io', true],
        ['example.com', 'com', false], ['example.co.uk', 'co.uk', false], ['me.github.io', 'github.io', false], ['example.com', 'login.example.com', false], ['notexample.com', 'example.com', false],
        ['example.com', '.com', false], ['login.example.com', '.example.com', false], ['shop.localhost', 'localhost', false], ['example.com', '', false], ['a.example.com', 'example.org', false],
    ]) if (await speaks_for(host, site) !== may) { bad++; console.log(`FAILED ${host} for ${site || 'nothing'}`); }
    if (!bad) console.log('ok which sites a page may speak for');
    app.exit(bad ? 1 : 0);
});
