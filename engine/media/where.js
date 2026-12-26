// Where the computer is, for pages the reader lets know. Chromium would ask Google; this asks the system, by
// ../where.c, and hands the answer over. It runs only while a page that asked is open.
'use strict';
const { spawn } = require('child_process'), path = require('path');

class Where {
    constructor(program = [path.join(__dirname, '..', 'run.sh'), 'push', 'where'], patience = 12000) {
        this.program = program;
        this.patience = patience;
        this.pages = new Set(); // the web contents that asked
        this.first = null;      // settles with the first answer
        this.last = null;
    }

    tell(wc) {
        // Without a place Chromium says that there is none, and still does not go looking by itself.
        const [latitude, longitude, accuracy] = this.last || [];
        return wc.debugger.sendCommand('Emulation.setGeolocationOverride', this.last ? { latitude, longitude, accuracy } : {}).catch(() => { });
    }

    start() {
        let done, rest = '';
        this.first = new Promise(r => { done = r; });
        const late = setTimeout(() => done(), this.patience), p = this.child = spawn(this.program[0], this.program.slice(1), { stdio: ['pipe', 'pipe', 'ignore'] });
        const over = () => { clearTimeout(late); done(); };
        p.stdin.on('error', () => { });
        p.on('error', over);
        p.on('exit', () => { if (this.child === p) { this.child = this.first = null; } over(); });
        p.stdout.on('data', d => {
            const lines = (rest += d).split('\n');
            rest = lines.pop();
            for (const line of lines) {
                const n = line.split(' ').map(Number);
                if (this.child !== p) return;
                this.last = n.length === 3 && n.every(Number.isFinite) ? n : null;
                for (const wc of this.pages) this.tell(wc);
                over();
            }
        });
    }

    // Settles when the page may be told that it is allowed.
    async want(wc) {
        this.pages.add(wc);
        if (!this.first) this.start();
        await this.first;
        await this.tell(wc);
    }

    // The page is gone, or another one is in its place.
    drop(wc) {
        if (!this.pages.delete(wc) || this.pages.size || !this.child) return;
        const p = this.child;
        this.child = this.first = this.last = null;
        p.stdin.end();
        setTimeout(() => p.kill(), 2000).unref();
    }
}

module.exports = { Where };
