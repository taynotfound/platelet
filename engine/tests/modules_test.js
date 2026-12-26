// The same modules, run by the engine itself and put together by engine/modules.js, have to say the same.
const fs = require("fs"), path = require("path"), vm = require("vm"), assert = require("assert");
const here = path.join(__dirname, "modules"), engine = path.join(__dirname, "..");
const parse = new Function(fs.readFileSync(engine + "/third_party/module-lexer.js", "utf8").replace(/\bexport (?=const|function)/g, "") + "\nreturn parse;")();
const make = (0, eval)(fs.readFileSync(engine + "/modules.js", "utf8"));
const read = p => { try { return fs.readFileSync(path.join(here, p), "utf8"); } catch { return null; } };
const show = async m => { const got = {}; for (const k of Object.keys(m).sort()) got[k] = typeof m[k] === "function" ? new m[k](5).name() + new m[k](5).area() : k === "again" ? [m[k].lazy, m[k].default(), Object.keys(m[k]).sort()] : k === "bee" ? { ...m[k] } : m[k]; return JSON.stringify(got); };
(async () => {
    const real = await show(await import(here + "/main.js"));
    const world = () => { const c = vm.createContext({ URL, console, chrome: { runtime: { getURL: p => "ext://id/" + p } } }); c.globalThis = c; return c; };
    const list = () => fs.readdirSync(here, { recursive: true }).join("\n");
    const script = make(parse, read, list)("loader.js", read("loader.js"));
    const c = world(); vm.runInContext(script, c);
    assert.equal(await show(await c.told), real);
    console.log("ok  the same as native modules:", real.length, "characters");
    const run = async (files, entry) => { const w = world(), out = make(parse, p => files[p] ?? null, () => Object.keys(files).join("\n"))("l.js", entry); if (out === null) return null; vm.runInContext(out, w); return w; };
    assert.equal(await run({}, "const a = 1; // import('x')"), null); console.log("ok  scripts without import() are left alone");
    let w = await run({ "a.js": "import './gone.js'" }, "globalThis.t = import(chrome.runtime.getURL('a.js')).catch(e => e.message)"); assert.match(await w.t, /gone\.js/); console.log("ok  a missing file rejects");
    w = await run({ "a.js": "throw new Error('boom')" }, "globalThis.t = import(chrome.runtime.getURL('a.js')).catch(e => e.message)"); assert.equal(await w.t, "boom"); console.log("ok  an error rejects");
    w = await run({ "a.js": "export const" }, "globalThis.t = import(chrome.runtime.getURL('a.js')).catch(e => e.name)"); assert.equal(await w.t, "SyntaxError"); console.log("ok  broken code rejects");
    w = await run({}, "globalThis.t = import('https://evil.example/x.js').catch(e => e.message)"); assert.match(await w.t, /own modules/); console.log("ok  nothing from elsewhere");
    w = await run({ "a.js": "globalThis.n = (globalThis.n ?? 0) + 1" }, "globalThis.t = Promise.all([1, 2].map(() => import(chrome.runtime.getURL('a.js'))))"); await w.t; assert.equal(w.n, 1); console.log("ok  a module runs once");
    console.log("all well");
})().catch(e => { console.error(e); process.exit(1); });
