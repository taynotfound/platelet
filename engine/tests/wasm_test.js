// Compares app/wasm.blood with node's WebAssembly engine: every numeric instruction on awkward
// numbers, plus control flow, memory and tables.
//
// usage: node wasm_test.js WASM_CHECK
const fs = require("fs"), os = require("os"), path = require("path"), { execFileSync } = require("child_process");

const leb = (n) => { const o = []; do { let b = Number(BigInt(n) & 127n); n = BigInt(n) >> 7n; if (n) b |= 128; o.push(b); } while (n); return o; };
const sleb = (n) => { n = BigInt(n); const o = []; for (;;) { const b = Number(n & 127n); n >>= 7n; if ((n === 0n && !(b & 64)) || (n === -1n && b & 64)) { o.push(b); return o; } o.push(b | 128); } };
const vec = (a) => [...leb(a.length), ...a.flat()];
const section = (id, body) => [id, ...leb(body.length), ...body];
const I = 0x7f, L = 0x7e, F = 0x7d, D = 0x7c;
const bytes = (T, x) => [...new Uint8Array(new T([x]).buffer)];
const ints = [0, 1, -1, 2, 7, 31, 32, 33, -5, 255, 128, 32768, 0x7fffffff, -0x80000000, 0x12345678];
const longs = [...ints, 63n, 64n, 1n << 31n, 1n << 32n, (1n << 53n) + 1n, (1n << 63n) - 1n, -(1n << 63n), 0x123456789abcdefn];
const floats = [0, -0, 1, -1, 0.5, 1.5, 2.5, -0.5, -1.5, 3.7, -0.9, 1e10, -1e10, 2147483647, 2147483648, -2147483648, -2147483649, 4294967295, 4294967296, 9.3e18, -9223372036854775808, 1.9e19, 1e-40, 1e300, Infinity, -Infinity, NaN];
const put = { [I]: (x) => [0x41, ...sleb(x)], [L]: (x) => [0x42, ...sleb(x)], [F]: (x) => [0x43, ...bytes(Float32Array, x)], [D]: (x) => [0x44, ...bytes(Float64Array, x)] };
const some = { [I]: ints, [L]: longs, [F]: floats, [D]: floats };
// Leaves any result as an i64. NaNs may differ in their bits, so they all become one number.
const out = { [I]: [0xad], [L]: [], [F]: [0x22, 0, 0x20, 0, 0x20, 0, 0x5b, 0x04, L, 0x20, 0, 0xbc, 0xad, 0x05, 0x42, 1, 0x0b], [D]: [0x22, 1, 0x20, 1, 0x20, 1, 0x61, 0x04, L, 0x20, 1, 0xbd, 0x05, 0x42, 1, 0x0b] };
out[F] = [0x21, 0, ...out[F].slice(2)]; out[D] = [0x21, 1, ...out[D].slice(2)];
const range = (a, b) => Array.from({ length: b - a + 1 }, (_, i) => a + i);

const funcs = [], names = [];
const add = (name, code) => { names.push(name); funcs.push(code); };
const one = (op, from, to) => { for (const x of some[from]) add(`${op} ${x}`, [...put[from](x), ...[op].flat(), ...out[to]]); };
const two = (op, from, to) => { for (const x of some[from]) for (const y of some[from]) add(`${op} ${x} ${y}`, [...put[from](x), ...put[from](y), op, ...out[to]]); };
one(0x45, I, I); one(0x50, L, I);
range(0x46, 0x4f).forEach((o) => two(o, I, I)); range(0x51, 0x5a).forEach((o) => two(o, L, I));
range(0x5b, 0x60).forEach((o) => two(o, F, I)); range(0x61, 0x66).forEach((o) => two(o, D, I));
range(0x67, 0x69).forEach((o) => one(o, I, I)); range(0x6a, 0x78).forEach((o) => two(o, I, I));
range(0x79, 0x7b).forEach((o) => one(o, L, L)); range(0x7c, 0x8a).forEach((o) => two(o, L, L));
range(0x8b, 0x91).forEach((o) => one(o, F, F)); range(0x92, 0x98).forEach((o) => two(o, F, F));
range(0x99, 0x9f).forEach((o) => one(o, D, D)); range(0xa0, 0xa6).forEach((o) => two(o, D, D));
[[L, I], [F, I], [F, I], [D, I], [D, I], [I, L], [I, L], [F, L], [F, L], [D, L], [D, L], [I, F], [I, F], [L, F], [L, F], [D, F], [I, D], [I, D], [L, D], [L, D], [F, D], [F, I], [D, L], [I, F], [L, D], [I, I], [I, I], [L, L], [L, L], [L, L]].forEach(([a, b], i) => one(0xa7 + i, a, b));
[[F, I], [F, I], [D, I], [D, I], [F, L], [F, L], [D, L], [D, L]].forEach(([a, b], i) => one([0xfc, i], a, b));

// Memory: every load of a stored pattern, edges included.
const pattern = [0x41, 16, 0x42, ...sleb(-0x123456789abcdefn), 0x37, 0, 0];
[[0x28, I], [0x29, L], [0x2a, F], [0x2b, D], [0x2c, I], [0x2d, I], [0x2e, I], [0x2f, I], ...range(0x30, 0x35).map((o) => [o, L])].forEach(([o, t]) => {
    for (const at of [13, 16, 17, 20, 65528, 65529, 65535, 65536, -1]) add(`load ${o} ${at}`, [...pattern, 0x41, ...sleb(at), o, 0, 0, ...out[t]]);
    add(`load ${o} offset`, [...pattern, 0x41, 1, o, 0, 15, ...out[t]]);
});
[[0x36, I], [0x37, L], [0x38, F], [0x39, D], [0x3a, I], [0x3b, I], ...range(0x3c, 0x3e).map((o) => [o, L])].forEach(([o, t]) => {
    for (const at of [32, 33, 65535, 65532]) add(`store ${o} ${at}`, [0x41, 32, 0x42, 0, 0x37, 0, 0, 0x41, ...sleb(at), ...put[t](-3), o, 0, 0, 0x41, 32, 0x29, 0, 0]);
});
const i32 = (n) => [0x41, ...sleb(n)], i64 = (n) => [0x42, ...sleb(n)];
const copy = (a, b, n) => [...i32(a), ...i32(b), ...i32(n), 0xfc, 10, 0, 0];
add("copy up", [...pattern, ...copy(18, 16, 8), ...i32(18), 0x29, 0, 0]);
add("copy down", [...pattern, ...copy(14, 16, 8), ...i32(14), 0x29, 0, 0]);
add("copy past the end", [...copy(65530, 0, 8), ...i64(1)]);
add("fill", [...i32(64), ...i32(0x1ab), ...i32(5), 0xfc, 11, 0, ...i32(62), 0x29, 0, 0]);
add("init", [...i32(80), ...i32(1), ...i32(3), 0xfc, 8, 1, 0, ...i32(80), 0x28, 0, 0, 0xad]);
add("init past the end", [...i32(80), ...i32(3), ...i32(3), 0xfc, 8, 1, 0, ...i64(1)]);
add("data", [...i32(1000), 0x28, 0, 0, 0xad]);
add("grow", [...i32(1), 0x40, 0, 0xad, ...i32(5000), 0x40, 0, 0xad, 0x7c, 0x3f, 0, 0xad, 0x7c]);
// Control flow. Helper functions sit after the tests: fib, two results, and one endless recursion.
const H = () => funcs.length;
const loop = [...i64(0), 0x21, 2, 0x02, 0x40, 0x03, 0x40, 0x20, 2, ...i64(1), 0x7c, 0x22, 2, ...i64(1000), 0x59, 0x0d, 1, 0x0c, 0, 0x0b, 0x0b, 0x20, 2];
add("loop", loop);
for (const n of [0, 1, 2, 3, 99, -1]) add(`br_table ${n}`, [0x02, L, 0x02, L, 0x02, L, ...i64(7), ...i32(n), 0x0e, 2, 0, 1, 2, 0x0b, ...i64(10), 0x7c, 0x0b, ...i64(100), 0x7c, 0x0b]);
for (const c of [0, 1]) {
    add(`if ${c}`, [...i32(c), 0x04, L, ...i64(5), 0x05, ...i64(6), 0x0b]);
    add(`if alone ${c}`, [...i64(3), 0x21, 2, ...i32(c), 0x04, 0x40, ...i64(4), 0x21, 2, 0x0b, 0x20, 2]);
    add(`select ${c}`, [...i64(5), ...i64(6), ...i32(c), 0x1b]);
    add(`return ${c}`, [0x02, 0x40, ...i64(1), ...i64(2), ...i32(c), 0x04, 0x40, ...i64(9), 0x0f, 0x0b, 0x1a, 0x1a, 0x0b, ...i64(8)]);
    add(`br with extra values ${c}`, [0x02, L, ...i64(1), ...i64(2), ...i32(c), 0x0d, 0, 0x7c, 0x0b]);
}
add("unreachable", [0x00]);
const at = names.length + 9;
add("fib", [...i64(20), 0x10, ...leb(at)]);
add("two results", [...i64(20), 0x10, ...leb(at + 1), 0x7d]);
add("block parameter", [...i64(20), 0x02, 1, ...i64(2), 0x7e, 0x0b]);
add("loop parameter", [...i64(1), 0x03, 1, ...i64(3), 0x7e, 0x22, 2, 0x20, 2, ...i64(500), 0x53, 0x0d, 0, 0x0b]);
add("indirect", [...i64(10), ...i32(1), 0x11, 1, 0]);
add("indirect wrong type", [...i32(1), 0x11, 0, 0]);
add("indirect empty", [...i64(1), ...i32(3), 0x11, 1, 0]);
add("indirect outside", [...i64(1), ...i32(77), 0x11, 1, 0]);
add("too deep", [0x10, ...leb(at + 2)]);
if (names.length !== at) throw Error("helper index");
const tests = names.length;
const body = (code, locals) => { const b = [...vec(locals), ...code, 0x0b]; return [...leb(b.length), ...b]; };
const locals = [[1, F], [1, D], [1, L]];
const codes = funcs.map((c) => body(c, locals));
codes.push(body([0x20, 0, ...i64(2), 0x53, 0x04, L, 0x20, 0, 0x05, 0x20, 0, ...i64(1), 0x7d, 0x10, ...leb(at), 0x20, 0, ...i64(2), 0x7d, 0x10, ...leb(at), 0x7c, 0x0b], []));
codes.push(body([0x20, 0, 0x20, 0, ...i64(3), 0x7e], []));
codes.push(body([0x10, ...leb(at + 2)], []));
const types = [[0x60, 0, 1, L], [0x60, 1, L, 1, L], [0x60, 1, L, 2, L, L]];
const module_ = (codes, kinds, n) => new Uint8Array([0, 0x61, 0x73, 0x6d, 1, 0, 0, 0,
    ...section(1, vec(types)), ...section(3, vec(kinds.map((k) => [k]))), ...section(4, [1, 0x70, 0, 4]), ...section(5, [1, 1, 1, ...leb(1024)]),
    ...section(7, [...leb(n), ...range(0, n - 1).flatMap((i) => { const s = [...Buffer.from("t" + i)]; return [s.length, ...s, 0, ...leb(i)]; })]),
    ...section(9, [1, 0, 0x41, 1, 0x0b, 1, ...leb(at)]), ...section(12, [2]), ...section(10, [...leb(codes.length), ...codes.flat()]),
    ...section(11, [2, 0, 0x41, ...sleb(1000), 0x0b, 4, 1, 2, 3, 4, 1, 4, 9, 8, 7, 6])]);
const code = module_(codes, [...funcs.map(() => 0), 1, 2, 0], tests);

const e = new WebAssembly.Instance(new WebAssembly.Module(code)).exports;
const want = names.map((_, i) => { try { return BigInt.asUintN(64, e["t" + i]()).toString(); } catch { return "trap"; } });
const dir = fs.mkdtempSync(path.join(os.tmpdir(), "wasm-test-"));
try {
    const file = path.join(dir, "a.wasm");
    fs.writeFileSync(file, code);
    const got = execFileSync(process.argv[2], [file, String(tests)], { maxBuffer: 1 << 26 }).toString().trim().split("\n");
    let wrong = 0;
    want.forEach((w, i) => { if (w !== got[i] && wrong++ < 15) console.log(`WRONG ${names[i]}: got ${got[i]}, want ${w}`); });
    console.log(`${tests - wrong} of ${tests} agree (${want.filter((w) => w === "trap").length} of them faults)`);
    // Damaged programs must end in a refusal or a fault, never in a crash of Platelet itself.
    let seed = 1, crashed = 0;
    const next = (n) => (seed = (seed * 48271) % 2147483647) % n;
    const small = module_([...range(tests - 30, tests - 1), tests, tests + 1, tests + 2].map((i) => codes[i]), [...range(1, 30).map(() => 0), 1, 2, 0], 30);
    for (let i = 0; i < 400; i++) {
        const b = small.slice();
        for (let k = 0; k <= next(4); k++) b[8 + next(b.length - 8)] = next(256);
        fs.writeFileSync(file, b);
        try { execFileSync(process.argv[2], [file, "30"], { stdio: "pipe", timeout: 20000 }); } catch (x) {
            if (x.status !== 1 || !String(x.stderr).startsWith("refused")) { if (crashed++ < 5) { console.log("CRASH", i, x.status, x.signal, String(x.stderr).slice(0, 300)); fs.writeFileSync(path.join(os.tmpdir(), `wasm-crash-${i}.wasm`), b); } }
        }
    }
    console.log(`${400 - crashed} of 400 damaged programs handled`);
    process.exitCode = wrong || crashed ? 1 : 0;
} finally { fs.rmSync(dir, { recursive: true }); }
