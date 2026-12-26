// Spelling, by ../spell.c: words go to a small program on this computer and nowhere else. It is started by the first
// word, and ended when nothing was asked for a while.
'use strict';
const { spawn } = require('child_process'), path = require('path');
const IDLE = 60000;

class Speller {
    constructor(program = [path.join(__dirname, '..', 'run.sh'), 'push', 'spell']) {
        this.program = program;
        this.on = false;
        this.seq = 0;
        this.waiting = new Map();
    }

    end() {
        const p = this.child;
        clearTimeout(this.idle);
        this.child = null;
        for (const done of this.waiting.values()) done([]);
        this.waiting.clear();
        p?.stdin.end();
    }

    start() {
        let rest = '';
        const p = this.child = spawn(this.program[0], this.program.slice(1), { stdio: ['pipe', 'pipe', 'ignore'] }), over = () => { if (this.child === p) this.end(); };
        p.stdin.on('error', () => { });
        p.on('error', over);
        p.on('exit', over);
        p.stdout.setEncoding('utf8');
        p.stdout.on('data', d => {
            const lines = (rest += d).split('\n');
            rest = lines.pop();
            for (const line of lines) {
                const [n, ...words] = line.split('\t');
                this.waiting.get(+n)?.(words);
                this.waiting.delete(+n);
            }
        });
    }

    // Answers with words: the wrong ones, or what they could have been.
    ask(verb, words) {
        words = [...new Set(words)].filter(w => typeof w === 'string' && w && w.length < 100 && !/[\t\r\n\0]/.test(w)).slice(0, 5000);
        if (!this.on || !words.length || this.waiting.size > 200) return Promise.resolve([]);
        if (!this.child) this.start();
        clearTimeout(this.idle);
        this.idle = setTimeout(() => this.end(), IDLE);
        return new Promise(done => {
            const n = ++this.seq;
            this.waiting.set(n, done);
            this.child.stdin.write([n, verb, ...words].join('\t') + '\n');
        });
    }
}

module.exports = { Speller };
