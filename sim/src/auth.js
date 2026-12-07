// Admin password, sessions, CSRF and login throttling, as docs/API.md specifies and the firmware
// will implement (mbedTLS PBKDF2 + esp_random). Kept in plain JS here so the page can be tested.
import { pbkdf2Sync, randomBytes, timingSafeEqual } from "node:crypto";

export const PBKDF2_ITERATIONS = 10000;
const SESSION_IDLE_MS = 30 * 60 * 1000;
const MAX_SESSIONS = 4;
const FREE_FAILURES = 5;
const LOCK_BASE_MS = 30 * 1000;
const LOCK_MAX_MS = 15 * 60 * 1000;

export function validPassword(pw) {
    return typeof pw === "string" && pw.length >= 8 && pw.length <= 64;
}

export function hashPassword(pw, salt = randomBytes(16), iterations = PBKDF2_ITERATIONS) {
    const hash = pbkdf2Sync(pw, salt, iterations, 32, "sha256");
    return { salt: salt.toString("hex"), iterations, hash: hash.toString("hex") };
}

export function checkPassword(pw, stored) {
    if (!stored || typeof pw !== "string") return false;
    const got = pbkdf2Sync(pw, Buffer.from(stored.salt, "hex"), stored.iterations, 32, "sha256");
    return timingSafeEqual(got, Buffer.from(stored.hash, "hex"));
}

export class Sessions {
    constructor(now = () => Date.now()) {
        this.now = now;
        this.map = new Map(); // token -> { csrf, last }
        this.failures = 0;
        this.lockedUntil = 0;
    }

    create() {
        this.#expire();
        if (this.map.size >= MAX_SESSIONS) {
            const oldest = [...this.map.entries()].sort((a, b) => a[1].last - b[1].last)[0][0];
            this.map.delete(oldest);
        }
        const token = randomBytes(16).toString("hex");
        const s = { csrf: randomBytes(16).toString("hex"), last: this.now() };
        this.map.set(token, s);
        return { token, csrf: s.csrf };
    }

    get(token) {
        this.#expire();
        const s = token && this.map.get(token);
        if (!s) return null;
        s.last = this.now();
        return s;
    }

    drop(token) {
        this.map.delete(token);
    }

    dropAllExcept(token) {
        for (const t of this.map.keys()) if (t !== token) this.map.delete(t);
    }

    clear() {
        this.map.clear();
    }

    #expire() {
        const cutoff = this.now() - SESSION_IDLE_MS;
        for (const [t, s] of this.map) if (s.last < cutoff) this.map.delete(t);
    }

    // Login throttling: returns seconds to wait, or 0 if a login attempt may proceed.
    retryAfter() {
        const wait = this.lockedUntil - this.now();
        return wait > 0 ? Math.ceil(wait / 1000) : 0;
    }

    loginFailed() {
        this.failures++;
        if (this.failures >= FREE_FAILURES) {
            const ms = Math.min(LOCK_MAX_MS, LOCK_BASE_MS * 2 ** (this.failures - FREE_FAILURES));
            this.lockedUntil = this.now() + ms;
        }
    }

    loginSucceeded() {
        this.failures = 0;
        this.lockedUntil = 0;
    }
}

export function csrfOk(session, header) {
    if (!session || typeof header !== "string" || header.length !== session.csrf.length) return false;
    return timingSafeEqual(Buffer.from(header), Buffer.from(session.csrf));
}
