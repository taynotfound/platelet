// Page scripts of an extension that load more of its code with `import()`. WebKit runs such modules among the
// page's own scripts, where nothing of the extension is there. So they are put together here, before a page
// sees them: every module that can be reached becomes a function in one ordinary script, and `import()` calls it.
// `parse` is es-module-lexer's, `read` gives a file of the extension as text or null, `list` the names of all, a line each.
(parse, read, list) => {
    const MOST = 12 << 20;
    const slash = path => { const out = []; for (const p of path.split("/")) if (p === "..") out.pop(); else if (p && p !== ".") out.push(p); return out.join("/"); };
    const beside = (path, spec) => /^\.\.?\//.test(spec) ? slash(path.replace(/[^/]*$/, "") + spec) : spec[0] === "/" ? slash(spec) : null;
    const fits = code => { try { new Function(code); return true; } catch { return false; } };
    const apply = (text, edits) => {
        let out = "", at = 0;
        for (const [from, to, put] of edits.sort((a, b) => a[0] - b[0])) { if (from < at) continue; out += text.slice(at, from) + put; at = to; }
        return out + text.slice(at);
    };
    const quoted = JSON.stringify;

    return (path, entry) => {
        const files = new Map(), wanted = [];
        let size = 0;
        // Files that are named anywhere in `text`: loaders often keep the name apart from the `import()`.
        const named = (text, base) => { for (const m of text.matchAll(/(["'`])((?:(?!\1)[^\\\n$]){1,300}\.m?js)\1/g)) for (const p of [beside(base, m[2]), slash(m[2])]) if (p) wanted.push(p); };
        // A name that is only put together when it runs, such as `./lang/${x}.js`: whatever fits.
        const fitting = (imports, base) => {
            for (const i of imports) {
                if (i.type !== "dynamic" || !i.glob || !/[^*./]/.test(i.specifier)) continue;
                const like = i.specifier.split("*").map(s => s.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")).join("[^/]*");
                const way = /^\.\.?\//.test(i.specifier) ? base.replace(/[^/]*$/, "") : "";
                const test = new RegExp("^" + like.replace(/^(\\\.\/)+|^\//, "") + "$");
                for (const f of list().split("\n")) if (/\.m?js$/.test(f) && f.startsWith(way) && test.test(f.slice(way.length))) wanted.push(f);
            }
        };
        const calls = (text, imports, call) => imports.filter(i => i.type === "dynamic").map(i => [i.importStart, i.importStart + 6, call]);

        const take = path => {
            if (files.has(path)) return files.get(path);
            const text = read(path);
            if (text === null || (size += text.length) > MOST) return null;
            const mod = { deps: [], stars: [], own: new Map(), bind: [], code: "", slow: false };
            files.set(path, mod);
            let imports, exports;
            try { [imports, exports] = parse(text); } catch (e) { mod.wrong = String(e?.message ?? e); return mod; }
            const edits = calls(text, imports, "$import");
            const dep = spec => { const p = beside(path, spec) ?? spec; if (!mod.deps.includes(p)) mod.deps.push(p); return p; };
            for (const i of imports) {
                if (i.type === "import-meta") edits.push([i.importStart, i.importEnd, "$meta"]);
                if (i.type !== "static" && i.type !== "reexport-star") continue;
                const from = dep(i.specifier), said = text.slice(i.importStart, i.importEnd);
                edits.push([i.importStart, i.importEnd, ";"]);
                if (!said.startsWith("import")) continue;
                const clause = said.slice(6, i.start - i.importStart).replace(/\/\*[^]*?\*\/|\/\/.*$/gm, " ").replace(/["'`]\s*$/, "").replace(/\bfrom\s*$/, "").trim();
                const list = clause.match(/\{([^]*)\}/), rest = clause.replace(/\{[^]*\}/, "");
                for (const one of list ? list[1].split(",") : []) {
                    const m = one.trim().match(/^("(?:[^"\\]|\\.)*"|'(?:[^'\\]|\\.)*'|[^\s]+)(?:\s+as\s+(\S+))?$/);
                    if (m) mod.bind.push([m[2] ?? m[1], from, /^["']/.test(m[1]) ? m[1].slice(1, -1) : m[1]]);
                }
                for (const one of rest.split(",").map(s => s.trim()).filter(Boolean)) {
                    const m = one.match(/^\*\s*as\s+(\S+)$/);
                    mod.bind.push(m ? [m[1], from, null] : [one, from, "default"]);
                }
            }
            const seen = new Set();
            for (const e of exports) {
                if (e.type === "reexport-all") { mod.stars.push(dep(e.from)); continue; }
                if (e.type === "reexport") { mod.own.set(e.name, [dep(e.from), e.importName]); continue; }
                const at = e.exportStart, after = text.slice(at + 6).match(/^(?:\s|\/\*[^]*?\*\/|\/\/.*\n)*/)[0].length + at + 6;
                let local = e.localName;
                if (e.name === "default" && text.startsWith("default", after) && !seen.has(at)) {
                    const body = text.slice(after + 7), kind = body.match(/^\s*(?:(?:async\s+)?function\b\s*\*?|class\b)/);
                    const name = kind && body.slice(kind[0].length).match(/^\s*([\p{ID_Start}$_][\p{ID_Continue}$\u200c\u200d]*)/u)?.[1];
                    if (kind && name && name !== "extends") { local = name; edits.push([at, after + 7, ""]); }
                    else if (kind) { local = "$default"; edits.push([at, after + 7, ""], [after + 7 + kind[0].length, after + 7 + kind[0].length, " $default "]); }
                    else { local = "$default"; edits.push([at, after + 7, "const $default = "]); }
                } else if (text[after] === "{") {
                    if (!seen.has(at)) edits.push([at, text.indexOf("}", after) + 1, ";"]);
                } else if (!seen.has(at)) edits.push([at, after, ""]);
                seen.add(at);
                mod.own.set(e.name, [null, local ?? e.name]);
            }
            mod.code = apply(text, edits);
            const whole = code => '"use strict";' + code + "\n";
            if (!fits("function* f($import, $meta) {" + whole(mod.code) + "}")) {
                if (fits("async function* f($import, $meta) {" + whole(mod.code) + "}")) mod.slow = true;
                else mod.wrong = "its code could not be read";
            }
            if (imports.some(i => i.type === "dynamic")) { named(text, path); fitting(imports, path); }
            for (const d of mod.deps) take(d);
            return mod;
        };

        let imports;
        try { [imports] = parse(entry); } catch { return null; }
        if (!imports.some(i => i.type === "dynamic")) return null;
        named(entry, path);
        fitting(imports, "");
        while (wanted.length) take(wanted.pop());

        // The names a module gives away through `export *`, with the module each is asked of.
        const starred = (path, seen = new Set()) => {
            const mod = files.get(path), out = new Map();
            if (!mod || seen.has(path)) return out;
            seen.add(path);
            for (const s of mod.stars) for (const n of [...files.get(s)?.own.keys() ?? [], ...starred(s, seen).keys()]) if (n !== "default" && !mod.own.has(n) && !out.has(n)) out.set(n, s);
            return out;
        };
        let out = "((all, start) => { globalThis.$plateletModules ??= new Map(); for (const p in all) $plateletModules.has(p) || $plateletModules.set(p, all[p]); globalThis.$plateletImport ??= start($plateletModules); })({\n";
        for (const [path, mod] of files) {
            if (mod.wrong) { out += `${quoted(path)}: { wrong: ${quoted(path + ": " + mod.wrong)} },\n`; continue; }
            const far = [...mod.own].filter(([, [from]]) => from !== null).map(([n, [from, name]]) => [n, from, name]).concat([...starred(path)].map(([n, from]) => [n, from, n]));
            const near = [...mod.own].filter(([, [from]]) => from === null).map(([n, [, local]]) => `${quoted(n)}: () => ${local}`);
            const names = [...mod.own.keys(), ...starred(path).keys()].sort();
            out += `${quoted(path)}: { names: ${quoted(names)}, deps: ${quoted(mod.deps)}, bind: ${quoted(mod.bind)}, far: ${quoted(far)}, slow: ${mod.slow}, code: function($scope) { with ($scope) { return ${mod.slow ? "async " : ""}function*($import, $meta) { "use strict"; yield { ${near.join(", ")} };\n${mod.code}\n} } } },\n`;
        }
        out += `}, all => {
    const getter = (o, n, get) => Object.defineProperty(o, n, { get, enumerable: true, configurable: true });
    const space = path => {
        const m = all.get(path);
        if (!m) throw new TypeError("Module not found: " + path);
        if (m.wrong) throw new SyntaxError(m.wrong);
        if (m.space) return m.space;
        m.space = Object.defineProperty(Object.create(null), Symbol.toStringTag, { value: "Module" });
        for (const n of m.names) getter(m.space, n, () => { throw new ReferenceError(n + " is not there yet"); });
        return m.space;
    };
    const root = (globalThis.browser ?? chrome).runtime.getURL("");
    const importer = base => async spec => {
        const url = new URL(spec, root + base).href, path = decodeURIComponent(url.slice(root.length).replace(/[?#].*/, ""));
        if (!url.startsWith(root)) throw new TypeError("Only the extension's own modules can be imported: " + url);
        space(path);
        // First everything is set up, so that functions are there for modules that need each other, then it runs.
        const order = [], visit = p => { const m = all.get(p); space(p); if (m.seen) return; m.seen = true; m.deps.forEach(visit); order.push(p); };
        visit(path);
        const failed = e => { for (const p of order) { all.get(p).ran ??= Promise.reject(e); all.get(p).ran.catch(() => {}); } };
        try {
            for (const p of order) {
                const m = all.get(p), scope = Object.create(null);
                for (const [n, from, name] of m.bind) getter(scope, n, name === null ? () => space(from) : () => { const s = space(from); if (!(name in s)) throw new SyntaxError(from + " has no export " + name); return s[name]; });
                for (const [n, from, name] of m.far) getter(space(p), n, name === null ? () => space(from) : () => space(from)[name]);
                m.run = m.code(scope)(importer(p), { url: root + p });
                const first = m.run.next(), near = (m.slow ? await first : first).value;
                for (const n in near) getter(space(p), n, near[n]);
            }
        } catch (e) { failed(e); }
        // In one go as long as nobody waits for anything, as a script would.
        for (const p of order) {
            const m = all.get(p);
            if (m.ran) continue;
            try { const end = m.run.next(); m.ran = m.slow ? end : Promise.resolve(); if (m.slow) await end; } catch (e) { failed(e); }
        }
        await all.get(path).ran;
        return space(path);
    };
    return importer("");
});
`;
        return out + apply(entry, calls(entry, imports, "$plateletImport"));
    };
}
