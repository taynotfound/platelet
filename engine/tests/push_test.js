// Tests how push messages are opened: `node engine/tests/push_test.js`. The second part needs Python's
// `cryptography`, whose encryption is not ours.
'use strict';
const assert = require('assert'), { execFileSync } = require('child_process'), path = require('path');
const { make_keys, good_key, open_message } = require('../media/push.js');

// The example of RFC 8291, section 5 and appendix A.
const rfc = { priv: 'q1dXpw3UpT5VOmu_cf_v6ih07Aems3njxI-JWgLcM94', p256dh: 'BCVxsr7N_eNgVRqvHtD0zTZsEc6-VV-JvLexhqUzORcxaOzi6-AYWXvTBHm4bjyPjs7Vd8pZGH6SRpkNtoIAiw4', auth: 'BTBZMqHH6r4Tts7J_aSIgg' };
const body = Buffer.from('DGv6ra1nlYgDCS1FRnbzlwAAEABBBP4z9KsN6nGRTbVYI_c7VJSPQTBtkgcy27mlmlMoZIIgDll6e3vCYLocInmYWAmS6TlzAC8wEqKK6PBru3jl7A_yl95bQpu6cVPTpK4Mqgkf1CXztLVBSt2Ks3oZwbuwXPXLWyouBWLVWGNWQexSgSxsj_Qulcy4a-fN', 'base64url');
assert.strictEqual(open_message(body, rfc).toString(), 'When I grow up, I want to be a watermelon');

const spoilt = Buffer.from(body); spoilt[spoilt.length - 1] ^= 1;
assert.throws(() => open_message(spoilt, rfc));
assert.throws(() => open_message(body, make_keys()));
assert.throws(() => open_message(body.subarray(0, 60), rfc));
assert.strictEqual(open_message(Buffer.alloc(0), rfc).length, 0);

assert(good_key(rfc.p256dh));
assert(!good_key('BAAA'));
assert(!good_key(Buffer.concat([Buffer.from([4]), Buffer.alloc(64, 7)]).toString('base64url')));

const k = make_keys();
assert(good_key(k.p256dh));
for (const text of ['', 'x', '{"a":"ü €"}', 'long '.repeat(700)]) {
    const code = 'import sys; sys.path.insert(0, sys.argv[1]); import push_server as p; sys.stdout.buffer.write(p.seal(sys.stdin.buffer.read(), sys.argv[2], sys.argv[3]))';
    const sealed = execFileSync('python3', ['-B', '-c', code, __dirname, k.p256dh, k.auth], { input: text });
    assert.strictEqual(open_message(sealed, k).toString(), text);
}
console.log('ok');
