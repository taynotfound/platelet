// Passkeys for pages, which this WebKit has no part for. Runs in the page's own world and only gives
// its requests and answers their usual form: who is asking, what is signed, and whether the reader
// agreed is all settled in the engine, so a page that tampers with this script fools only itself.
// The engine puts it into a function whose argument `vault` says whether there is a vault to keep keys in.
(() => {
    if (!isSecureContext || "PublicKeyCredential" in window) return;
    const waiting = new Map();
    let last = 0;
    const refuse = (name, why) => new DOMException(why, name);
    const toText = data => btoa(Array.from(new Uint8Array(data), c => String.fromCharCode(c)).join("")).replace(/\+/g, "-").replace(/\//g, "_").replace(/=/g, "");
    const toBytes = text => Uint8Array.from(atob(text.replace(/-/g, "+").replace(/_/g, "/")), c => c.charCodeAt(0)).buffer;
    const encode = (data, what) => {
        if (data instanceof ArrayBuffer) return toText(data);
        if (ArrayBuffer.isView(data)) return toText(data.buffer.slice(data.byteOffset, data.byteOffset + data.byteLength));
        throw new TypeError(`${what} must be an ArrayBuffer or a view of one`);
    };
    const send = ask => document.dispatchEvent(new CustomEvent("platelet-passkey", { detail: JSON.stringify(ask) }));

    // What the standard's objects hold, out of the page's way. Only this script can make them.
    const inside = new WeakMap();
    const make = (kind, data) => { const o = Object.create(kind.prototype); inside.set(o, data); return o; };
    const of = o => { const d = inside.get(o); if (!d) throw new TypeError("Illegal invocation"); return d; };
    const kind = (name, parent, fields, more = {}) => {
        const made = { [name]: class extends (parent || Object) { constructor() { throw new TypeError("Illegal constructor"); } } }[name];
        for (const f of fields) Object.defineProperty(made.prototype, f, { get() { return of(this)[f]; }, enumerable: true, configurable: true });
        for (const [f, value] of Object.entries(more)) Object.defineProperty(made.prototype, f, { value, writable: true, enumerable: true, configurable: true });
        Object.defineProperty(made.prototype, Symbol.toStringTag, { value: name, configurable: true });
        Object.defineProperty(window, name, { value: made, writable: true, configurable: true });
        return made;
    };
    const Credential = kind("Credential", null, ["id", "type"]);
    const Response = kind("AuthenticatorResponse", null, ["clientDataJSON"]);
    const Attestation = kind("AuthenticatorAttestationResponse", Response, ["attestationObject"], {
        getTransports() { return [...of(this).transports]; },
        getAuthenticatorData() { return of(this).authenticatorData.slice(0); },
        getPublicKey() { return of(this).publicKey.slice(0); },
        getPublicKeyAlgorithm() { return of(this).algorithm; },
    });
    const Assertion = kind("AuthenticatorAssertionResponse", Response, ["authenticatorData", "signature", "userHandle"]);
    const PublicKeyCredential = kind("PublicKeyCredential", Credential, ["rawId", "response", "authenticatorAttachment"], {
        getClientExtensionResults() { return structuredClone(of(this).extensions); },
        toJSON() {
            const d = of(this), r = of(d.response), response = { clientDataJSON: toText(r.clientDataJSON), authenticatorData: toText(r.authenticatorData) };
            if (r.attestationObject) Object.assign(response, { attestationObject: toText(r.attestationObject), transports: [...r.transports], publicKey: toText(r.publicKey), publicKeyAlgorithm: r.algorithm });
            else { response.signature = toText(r.signature); if (r.userHandle) response.userHandle = toText(r.userHandle); }
            return { id: d.id, rawId: d.id, type: d.type, authenticatorAttachment: d.authenticatorAttachment, clientExtensionResults: structuredClone(d.extensions), response };
        },
    });

    const kept = list => (list || []).filter(c => c.type === "public-key").map(c => encode(c.id, "A credential's id")).join(" ");
    const request = (ask, signal, finish) => new Promise((yes, no) => {
        const id = ++last;
        const stop = () => { waiting.delete(id); no(signal.reason); send({ id, kind: "abort" }); };
        waiting.set(id, answer => {
            waiting.delete(id);
            signal?.removeEventListener("abort", stop);
            if (answer.error) no(refuse(answer.error, answer.why)); else yes(finish(answer));
        });
        signal?.addEventListener("abort", stop, { once: true });
        send({ ...ask, id });
    });
    document.addEventListener("platelet-passkey-done", e => {
        if (typeof e.detail !== "string") return;
        const answer = JSON.parse(e.detail);
        waiting.get(answer.id)?.(answer);
    });

    // What a site wishes for, as numbers: whether the reader has to prove who they are, and where the key is
    // to be: 1 in this browser, 2 outside of it.
    const proof = word => ({ required: 2, discouraged: 0 })[word] ?? 1;
    const place = hints => ({ "security-key": 2, hybrid: 2 })[[...(hints || [])][0]] || 0;

    const create = async options => {
        const signal = options?.signal, o = options?.publicKey;
        signal?.throwIfAborted();
        if (!o) throw refuse("NotSupportedError", "Only passkeys can be made here.");
        if (!o.rp || !o.user || !o.pubKeyCredParams) throw new TypeError("rp, user and pubKeyCredParams are needed");
        if (o.rp.name === undefined || o.user.name === undefined || o.user.displayName === undefined) throw new TypeError("rp.name, user.name and user.displayName are needed");
        const user = encode(o.user.id, "user.id"), challenge = encode(o.challenge, "challenge");
        if (!user || user.length > 86) throw new TypeError("user.id must have 1 to 64 bytes");
        const kinds = [...o.pubKeyCredParams];
        // An empty list stands for these two. The vault makes only the first kind, security keys also the others.
        const algs = (kinds.length ? kinds.filter(k => k.type === "public-key").map(k => Number(k.alg)) : [-7, -257]).filter(a => a === -7 || a === -8 || a === -257);
        if (!algs.length) throw refuse("NotSupportedError", "None of these kinds of keys can be made here.");
        // A passkey must not turn up uninvited while the reader signs in some other way.
        if (options.mediation === "conditional") throw refuse("NotAllowedError", "Passkeys are only made on request here.");
        const wish = o.authenticatorSelection || {};
        const stay = wish.residentKey === undefined ? (wish.requireResidentKey ? 2 : 0) : { required: 2, preferred: 1 }[wish.residentKey] || 0;
        const where = { platform: 1, "cross-platform": 2 }[wish.authenticatorAttachment] ?? place(o.hints);
        if (where === 1 && !algs.includes(-7)) throw refuse("NotSupportedError", "None of these kinds of keys can be made here.");
        return request({
            kind: "create", challenge, site: o.rp.id === undefined ? "" : String(o.rp.id), given: o.rp.id !== undefined, proof: proof(wish.userVerification), wait: Number(o.timeout) || 0,
            list: kept(o.excludeCredentials), where: algs.includes(-7) ? where : 2, algs: algs.join(" "), direct: o.attestation === "direct" || o.attestation === "enterprise",
            userId: user, user: String(o.user.name), shown: String(o.user.displayName), name: String(o.rp.name), stay,
        }, signal, a => make(PublicKeyCredential, {
            id: a.credential, rawId: toBytes(a.credential), type: "public-key", authenticatorAttachment: a.outside ? "cross-platform" : "platform",
            extensions: o.extensions?.credProps ? { credProps: { rk: a.stays } } : {},
            response: make(Attestation, {
                clientDataJSON: toBytes(a.client), attestationObject: toBytes(a.attestation), authenticatorData: toBytes(a.data), publicKey: toBytes(a.key), algorithm: a.alg, transports: a.ways ? a.ways.split(",") : [],
            }),
        }));
    };

    const get = async options => {
        const signal = options?.signal, o = options?.publicKey;
        signal?.throwIfAborted();
        if (!o) { if (options?.password || options?.federated) return null; throw refuse("NotSupportedError", "Only passkeys can be asked for here."); }
        const challenge = encode(o.challenge, "challenge"), list = kept(o.allowCredentials);
        if (options.mediation === "silent") return null;
        // The page only wants passkeys offered beside its name field. Without a vault there is nothing to offer,
        // and the standard's way is to wait until the page gives up.
        const quiet = options.mediation === "conditional";
        if (quiet && !vault) return new Promise((_, no) => signal?.addEventListener("abort", () => no(signal.reason), { once: true }));
        return request({
            kind: "get", quiet, challenge, site: o.rpId === undefined ? "" : String(o.rpId), given: o.rpId !== undefined, proof: proof(o.userVerification), wait: Number(o.timeout) || 0, list,
            strangers: !list && !!o.allowCredentials?.length, where: place(o.hints),
        }, signal, a => make(PublicKeyCredential, {
            id: a.credential, rawId: toBytes(a.credential), type: "public-key", authenticatorAttachment: a.outside ? "cross-platform" : "platform", extensions: {},
            response: make(Assertion, { clientDataJSON: toBytes(a.client), authenticatorData: toBytes(a.data), signature: toBytes(a.signature), userHandle: a.handle ? toBytes(a.handle) : null }),
        }));
    };

    const describe = list => list?.map(c => ({ ...c, id: toBytes(c.id) }));
    const fixed = (o, more) => { for (const [name, value] of Object.entries(more)) Object.defineProperty(o, name, { value, writable: true, enumerable: true, configurable: true }); };
    fixed(PublicKeyCredential, {
        // The vault can check the master password, which proves who the reader is.
        async isUserVerifyingPlatformAuthenticatorAvailable() { return vault; },
        async isConditionalMediationAvailable() { return vault; },
        async getClientCapabilities() {
            return { conditionalCreate: false, conditionalGet: vault, hybridTransport: true, passkeyPlatformAuthenticator: vault, userVerifyingPlatformAuthenticator: vault, relatedOrigins: false,
                signalAllAcceptedCredentials: false, signalCurrentUserDetails: false, signalUnknownCredential: false };
        },
        parseCreationOptionsFromJSON(o) {
            const out = { ...o, challenge: toBytes(o.challenge), user: { ...o.user, id: toBytes(o.user.id) } };
            if (o.excludeCredentials) out.excludeCredentials = describe(o.excludeCredentials);
            return out;
        },
        parseRequestOptionsFromJSON(o) {
            const out = { ...o, challenge: toBytes(o.challenge) };
            if (o.allowCredentials) out.allowCredentials = describe(o.allowCredentials);
            return out;
        },
    });
    const Container = kind("CredentialsContainer", null, [], {
        create, get,
        async store() { throw refuse("NotSupportedError", "Passkeys are the only kind kept here."); },
        async preventSilentAccess() {},
    });
    const container = make(Container, {});
    Object.defineProperty(Navigator.prototype, "credentials", { get() { return container; }, enumerable: true, configurable: true });
})();
