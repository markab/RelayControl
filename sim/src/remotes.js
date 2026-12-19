// Remote access keys, as docs/API.md "Remotes" specifies and the firmware implements in
// components/web_ui/web_remote.c: a key reaches only the remote routes, and every request is
// signed (HMAC-SHA256) so the secret never crosses the network and a captured request can't
// be sent again.
import { createHmac, randomBytes, timingSafeEqual } from "node:crypto";

export const REMOTE_MAX = 4;
export const REMOTE_NAME_MAX = 24;

// What a remote signs: the nonce from hello, a rising sequence number, and the request itself.
export function remoteSignature(secretHex, nonce, seq, method, path, body = "") {
    return createHmac("sha256", Buffer.from(secretHex, "hex")).update(`${nonce}\n${seq}\n${method}\n${path}\n`).update(body).digest("hex");
}

export class Remotes {
    constructor(settings) {
        this.settings = settings;
        this.nonce = randomBytes(16).toString("hex"); // new at every start-up
        this.seq = new Map(); // id -> the last sequence number accepted, since start-up
    }

    get list() {
        return (this.settings.data.remotes ??= []);
    }

    find(id) {
        return typeof id === "string" ? this.list.find(k => k.id === id) : undefined;
    }

    lastSeq(id) {
        return this.seq.get(id) ?? 0;
    }

    add(name) {
        let id;
        do id = randomBytes(4).toString("hex"); while (this.find(id));
        const key = { id, name, secret: randomBytes(32).toString("hex") };
        this.list.push(key);
        this.settings.save();
        return key;
    }

    remove(id) {
        const i = this.list.findIndex(k => k.id === id);
        if (i < 0) return false;
        this.list.splice(i, 1);
        this.seq.delete(id);
        this.settings.save();
        return true;
    }

    // The key whose signature covers this request, or null. body is the raw POST body.
    verify(req, path, body) {
        const key = this.find(req.headers["x-rc-key"]);
        const seqText = req.headers["x-rc-seq"] ?? "";
        const sig = req.headers["x-rc-sig"] ?? "";
        // Digits only, no sign or leading zero: the signed text is exactly what was sent.
        if (!key || !/^[1-9][0-9]{0,9}$/.test(seqText) || !/^[0-9a-fA-F]{64}$/.test(sig)) return null;
        const seq = Number(seqText);
        if (seq > 0xffffffff || seq <= this.lastSeq(key.id)) return null; // seen already, or older: a repeat
        const want = remoteSignature(key.secret, this.nonce, seqText, req.method, path, body);
        if (!timingSafeEqual(Buffer.from(want, "hex"), Buffer.from(sig, "hex"))) return null;
        this.seq.set(key.id, seq); // only once the signature is good, so a forgery can't use numbers up
        return key;
    }
}
