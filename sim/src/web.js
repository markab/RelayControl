// Web server for the simulator: serves the real configuration page (../../web) and implements the
// device API from docs/API.md, so the page can be built and tested before the firmware serves it.
import { createServer } from "node:http";
import { createHash } from "node:crypto";
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";

import { Sessions, checkPassword, csrfOk, hashPassword, validPassword } from "./auth.js";
import { SENSOR_GPIO_OPTIONS, ValidationError, exposedSignature, travelTimes, validHostname, validateRelays } from "./config.js";
import { RelayError } from "./relays.js";
import { REMOTE_MAX, REMOTE_NAME_MAX, Remotes } from "./remotes.js";
import { qrMatrix } from "./qr.js";

const STATIC = {
    "/": ["index.html", "text/html; charset=utf-8"],
    "/index.html": ["index.html", "text/html; charset=utf-8"],
    "/app.js": ["app.js", "text/javascript; charset=utf-8"],
    "/app.css": ["app.css", "text/css; charset=utf-8"],
};
const SECURITY_HEADERS = {
    "X-Content-Type-Options": "nosniff",
    "Referrer-Policy": "no-referrer",
    "X-Frame-Options": "DENY",
    "Content-Security-Policy": "default-src 'self'; img-src 'self' data:; frame-ancestors 'none'; form-action 'self'",
};
const JSON_LIMIT = 8 * 1024;
const FIRMWARE_MAX = 0x3c0000; // ota_0 / ota_1 size in partitions.csv
const COOKIE = "rc_session";
const BOARD = "esp32s3-relay-6ch"; // tools/package_release.sh's slug: the cross-flash guard

class HttpError extends Error {
    constructor(status, message, extra = {}) {
        super(message);
        this.status = status;
        this.extra = extra;
    }
}

function readBody(req, limit) {
    return new Promise((resolve, reject) => {
        const chunks = [];
        let size = 0;
        req.on("data", c => {
            size += c.length;
            if (size > limit) {
                reject(new HttpError(413, "Too large"));
                req.destroy();
                return;
            }
            chunks.push(c);
        });
        req.on("end", () => resolve(Buffer.concat(chunks)));
        req.on("error", reject);
    });
}

function cookieToken(req) {
    const m = (req.headers.cookie || "").match(new RegExp(`(?:^|;\\s*)${COOKIE}=([0-9a-f]{32})`));
    return m?.[1];
}

// Minimal ESP application image check: header magic, then esp_app_desc_t after the first segment header.
function inspectImage(buf) {
    if (buf.length < 0x20 + 256 || buf[0] !== 0xe9) throw new HttpError(400, "Not an ESP32 firmware image");
    const desc = 0x20;
    if (buf.readUInt32LE(desc) !== 0xabcd5432) throw new HttpError(400, "Firmware image has no application description");
    const str = (off, len) => buf.subarray(desc + off, desc + off + len).toString("utf8").replace(/\0.*$/s, "");
    const project = str(48, 32);
    if (project !== "relaycontrol") throw new HttpError(400, `This image is for “${project || "unknown"}”, not RelayControl`);
    return { version: str(16, 32), project, date: `${str(96, 16)} ${str(80, 16)}`, idf: str(112, 32) };
}

// Dotted versions compared as numbers ("0.10.0" is newer than "0.9.0"); a suffix such as -sim is ignored.
export function isNewer(a, b) {
    const parts = v => String(v).split("-")[0].split(".").map(n => parseInt(n, 10) || 0);
    const x = parts(a), y = parts(b);
    for (let i = 0; i < Math.max(x.length, y.length); i++) {
        if ((x[i] ?? 0) !== (y[i] ?? 0)) return (x[i] ?? 0) > (y[i] ?? 0);
    }
    return false;
}

// The release manifest (tools/package_release.sh), from Pages or, for testing, a local file such as
// dist/esp32s3-relay-6ch/manifest.json. The firmware image must sit beside it.
async function fetchUpdateFile(manifest, name) {
    if (/^https?:\/\//.test(manifest)) {
        const url = name ? new URL(name, manifest) : new URL(manifest);
        let r;
        try {
            r = await fetch(url, { signal: AbortSignal.timeout(20000), cache: "no-store" });
        } catch (e) {
            throw new HttpError(502, `Couldn't reach the update site (${e.cause?.code || e.name})`);
        }
        if (!r.ok) throw new HttpError(502, `The update site answered ${r.status} for ${url.pathname}`);
        return Buffer.from(await r.arrayBuffer());
    }
    try {
        return readFileSync(name ? join(dirname(manifest), name) : manifest);
    } catch (e) {
        throw new HttpError(502, `Couldn't read ${name || manifest} (${e.code})`);
    }
}

async function readManifest(manifest) {
    let m;
    try {
        m = JSON.parse(await fetchUpdateFile(manifest));
    } catch (e) {
        if (e instanceof HttpError) throw e;
        throw new HttpError(502, "The update manifest isn't valid JSON");
    }
    if (typeof m?.version !== "string" || !/^\d+\.\d+\.\d+$/.test(m.version)) throw new HttpError(502, "The update manifest has no version");
    if (m.board !== BOARD) throw new HttpError(502, `The update manifest is for “${m.board}”, not this board`);
    const ota = m.ota;
    if (typeof ota?.path !== "string" || !/^[\w.-]+$/.test(ota.path) || !Number.isInteger(ota.size) || !/^[0-9a-f]{64}$/.test(ota.sha256 ?? "")) {
        throw new HttpError(502, "The update manifest has no usable firmware entry");
    }
    return m;
}

// A route's reply with a status other than 200.
class Reply {
    constructor(status, body) {
        this.status = status;
        this.body = body;
    }
}

export function startWeb({ port, webRoot, settings, door, relays, homekit, matter, identify, version, updateManifest, lanAddresses, log }) {
    const sessions = new Sessions();
    const remotes = new Remotes(settings);
    const started = Date.now();
    let install = { state: "idle" }; // the online install, as GET update/status reports it
    const hostname = () => settings.data.hostname;
    const doorEnabled = () => settings.data.relays.channels.some(c => c.role === "door_open");
    const ip = () => lanAddresses()[0] ?? "127.0.0.1";

    // No switches here: the magnet is at each one while the simulated door is at that end.
    const reedContact = end => {
        const d = settings.data.relays.door;
        if (d[`${end}_sensor_gpio`] === null) return null;
        return (door.snapshot().state === end) !== (d[`${end}_sensor_active`] === "absent");
    };

    const statusBody = () => ({
        device: {
            name: settings.name, hostname: hostname(), ip: ip(), mac: identity().mac, version,
            uptime_s: Math.floor((Date.now() - started) / 1000), rssi: -58, free_heap: null, simulated: true,
        },
        door: {
            enabled: doorEnabled(), ...door.snapshot(),
            sensors: settings.data.relays.door.closed_sensor_gpio !== null || settings.data.relays.door.open_sensor_gpio !== null,
            closed_sensor_contact: reedContact("closed"),
            open_sensor_contact: reedContact("open"),
            ...travelTimes(settings.data.relays.door.open_travel_s, settings.data.relays.door.close_travel_s),
        },
        relays: relays.snapshot(),
        homekit: { paired: homekit?.info().paired ?? false },
        matter: { commissioned: matter?.info().commissioned ?? false },
    });
    const identity = () => ({ mac: settings.identity.hapUsername });

    const doorCommand = (body, from) => {
        if (!doorEnabled()) throw new HttpError(409, "No relays are assigned to a garage door");
        if (!["open", "close", "stop"].includes(body.cmd)) throw new HttpError(400, "cmd must be open, close or stop");
        door.command(body.cmd, from);
        return {};
    };

    // Apply saved relay settings to the running door and relays.
    const applyRelays = () => {
        const r = settings.data.relays;
        relays.setConfig(r);
        door.pulseMs = r.door.pulse_ms;
        door.openTravelMs = r.door.open_travel_s * 1000;
        door.closeTravelMs = r.door.close_travel_s * 1000;
        door.stopMode = r.door.stop_mode;
    };

    const routes = {
        "GET session": ({ session }) => ({
            state: !settings.data.admin ? "setup" : session ? "ok" : "login",
            name: settings.name,
            ...(session ? { csrf: session.csrf } : {}),
        }),

        "POST setup": ({ body, res }) => {
            if (settings.data.admin) throw new HttpError(409, "Already set up");
            if (!validPassword(body.password)) throw new HttpError(400, "Use 8 to 64 characters");
            settings.data.admin = hashPassword(body.password);
            settings.save();
            log("web: admin password set");
            return newSession(res);
        },

        "POST login": ({ body, res, req }) => {
            if (!settings.data.admin) throw new HttpError(409, "Not set up yet");
            const client = req.socket.remoteAddress;
            const wait = sessions.retryAfter(client);
            if (wait) throw new HttpError(429, "Too many attempts", { retry_after_s: wait });
            if (!checkPassword(body.password, settings.data.admin)) {
                sessions.loginFailed(client);
                log(`web: failed login from ${client}`);
                const after = sessions.retryAfter(client);
                if (after) throw new HttpError(429, "Too many attempts", { retry_after_s: after });
                throw new HttpError(401, "Wrong password");
            }
            sessions.loginSucceeded(client);
            log(`web: login from ${client}`);
            return newSession(res);
        },

        "POST logout": ({ token, res }) => {
            sessions.drop(token);
            res.setHeader("Set-Cookie", `${COOKIE}=; HttpOnly; SameSite=Strict; Path=/; Max-Age=0`);
            return {};
        },

        "POST password": ({ body, token, req }) => {
            const client = req.socket.remoteAddress;
            const wait = sessions.retryAfter(client);
            if (wait) throw new HttpError(429, "Too many attempts", { retry_after_s: wait });
            if (!checkPassword(body.current, settings.data.admin)) {
                sessions.loginFailed(client);
                throw new HttpError(400, "The current password is wrong");
            }
            sessions.loginSucceeded(client);
            if (!validPassword(body.new)) throw new HttpError(400, "Use 8 to 64 characters");
            settings.data.admin = hashPassword(body.new);
            settings.save();
            sessions.dropAllExcept(token);
            log("web: admin password changed");
            return {};
        },

        "GET status": statusBody,

        "POST door": ({ body }) => doorCommand(body, "web"),

        // For remotes, signed with a remote access key in place of a login.
        "POST remote/hello": ({ body }) => {
            const key = remotes.find(body.key);
            if (!key) throw new HttpError(401, "Unknown remote key");
            return { nonce: remotes.nonce, seq: remotes.lastSeq(key.id), name: settings.name };
        },

        "GET remote/status": () => {
            const s = statusBody();
            return { name: s.device.name, version: s.device.version, door: s.door };
        },

        "POST remote/door": ({ body, remote }) => doorCommand(body, `remote "${remote.name}"`),

        // The admin's side of remote keys (Security tab).
        "GET remotes": () => ({ remotes: remotes.list.map(({ id, name }) => ({ id, name })), max: REMOTE_MAX }),

        "POST remotes/add": ({ body }) => {
            const name = body.name;
            if (typeof name !== "string" || name.length < 1 || Buffer.byteLength(name) > REMOTE_NAME_MAX) {
                throw new HttpError(400, `Give the remote a name of 1 to ${REMOTE_NAME_MAX} characters`);
            }
            if (/[\x00-\x1f]/.test(name)) throw new HttpError(400, "The name can't contain control characters");
            if (remotes.list.length >= REMOTE_MAX) throw new HttpError(409, `There are already ${REMOTE_MAX} remotes. Remove one first.`);
            const key = remotes.add(name);
            log(`web: remote key ${key.id} created for "${key.name}"`);
            // The only time the secret is sent: to the admin who asked for it.
            return { id: key.id, name: key.name, code: `rc1-${key.id}-${key.secret}` };
        },

        "POST remotes/remove": ({ body }) => {
            const key = remotes.find(body.id);
            if (!key || !remotes.remove(key.id)) throw new HttpError(404, "No such remote");
            log(`web: remote key ${key.id} ("${key.name}") removed`);
            return {};
        },

        "POST relay": ({ body }) => {
            try {
                relays.command(body.ch, body.action, body.ms);
            } catch (e) {
                if (e instanceof RelayError) throw new HttpError(409, e.message);
                throw e;
            }
            return {};
        },

        "POST identify": () => {
            identify("web page");
            return {};
        },

        "GET relays/config": () => ({ ...settings.data.relays, sensor_gpio_options: SENSOR_GPIO_OPTIONS }),

        "POST relays/config": ({ body }) => {
            const next = validateRelays(body);
            const repair_hint = exposedSignature(next) !== exposedSignature(settings.data.relays);
            settings.data.relays = next;
            settings.save();
            applyRelays();
            log(`web: relay roles saved: ${next.channels.map(c => `CH${c.ch}=${c.role}`).join(" ")}`);
            if (repair_hint) log("web: (the simulator still exposes only the garage door to HomeKit and Matter)");
            return { repair_hint };
        },

        "GET wifi": () => ({
            ssid: settings.data.wifi.ssid, connected: true, ip: ip(), rssi: -58, error: null,
            hostname: hostname(), name: settings.name,
        }),

        "GET wifi/scan": async () => {
            await new Promise(r => setTimeout(r, 1200)); // a real scan takes a moment
            const current = settings.data.wifi.ssid;
            return {
                networks: [
                    { ssid: current, rssi: -58, secure: true },
                    { ssid: "HomeNetwork-IoT", rssi: -61, secure: true },
                    { ssid: "Workshop IoT ", rssi: -72, secure: true }, // a name ending in a space
                    { ssid: "Neighbour 5G", rssi: -79, secure: true },
                    { ssid: "Café Guest", rssi: -86, secure: false },
                ].filter((n, i, a) => a.findIndex(m => m.ssid === n.ssid) === i),
            };
        },

        "POST wifi": ({ body }) => {
            const ssid = typeof body.ssid === "string" ? body.ssid : ""; // untrimmed, like the firmware
            if (!ssid || Buffer.byteLength(ssid) > 32) throw new HttpError(400, "Network name must be 1 to 32 bytes");
            if (body.password !== undefined && (typeof body.password !== "string" || body.password.length < 8 || body.password.length > 63)) {
                throw new HttpError(400, "Wi‑Fi passwords are 8 to 63 characters");
            }
            const keep = body.password === undefined && ssid === settings.data.wifi.ssid;
            settings.data.wifi = { ssid, hasPassword: keep ? settings.data.wifi.hasPassword : body.password !== undefined };
            settings.save();
            log(`web: Wi‑Fi set to "${ssid}" (simulated: a board would reconnect now)`);
            return { reconnecting: true };
        },

        "POST device": ({ body }) => {
            if (body.name !== undefined) {
                const name = typeof body.name === "string" ? body.name.trim() : "";
                if (!name || name.length > 32) throw new HttpError(400, "Name must be 1 to 32 characters");
                settings.name = name;
                log(`web: device name set to "${name}" (Apple Home and Alexa keep the name they were given)`);
            }
            if (body.hostname !== undefined) {
                if (!validHostname(body.hostname)) throw new HttpError(400, "Hostname: 1 to 32 of a-z, 0-9 and -, not starting or ending with -");
                settings.data.hostname = body.hostname;
                settings.save();
                log(`web: hostname set to ${body.hostname}.local (simulated)`);
            }
            return {};
        },

        "GET pairing": () => ({
            homekit: homekit && {
                setup_code: homekit.pincode, setup_uri: homekit.setupURI, qr: qrMatrix(homekit.setupURI), ...homekit.info(),
            },
            matter: matter && {
                manual_code: matter.manualPairingCode, qr_payload: matter.qrPairingCode, qr: qrMatrix(matter.qrPairingCode),
                ...matter.info(), allow_open: settings.data.matter.allow_open, type: settings.data.matter.type,
            },
        }),

        "POST homekit/reset": async () => {
            if (!homekit) throw new HttpError(409, "HomeKit isn't running in this simulator instance");
            await homekit.reset();
            log("web: HomeKit pairing reset");
            return {};
        },

        "POST matter": ({ body }) => {
            let restart_required = false;
            if (body.allow_open !== undefined) {
                if (typeof body.allow_open !== "boolean") throw new HttpError(400, "allow_open must be true or false");
                settings.data.matter.allow_open = body.allow_open;
                matter?.setAllowOpen(body.allow_open);
            }
            if (body.type !== undefined) {
                if (!["window", "closure"].includes(body.type)) throw new HttpError(400, "type must be window or closure");
                restart_required = body.type !== settings.data.matter.type;
                settings.data.matter.type = body.type;
            }
            settings.save();
            log(`web: Matter allow open=${settings.data.matter.allow_open} type=${settings.data.matter.type}`);
            return { restart_required };
        },

        "POST matter/window": async () => {
            if (!matter) throw new HttpError(409, "Matter isn't running in this simulator instance");
            await matter.openWindow();
            log("web: Matter pairing window opened for 15 minutes");
            return {};
        },

        "POST matter/remove": async ({ body }) => {
            if (!matter) throw new HttpError(409, "Matter isn't running in this simulator instance");
            if (!(await matter.removeFabric(body.fabric_index))) throw new HttpError(404, "No such paired app");
            log(`web: removed Matter fabric ${body.fabric_index}`);
            return {};
        },

        "GET firmware": () => ({
            version, project: "relaycontrol", build_date: "simulator", idf: "— (simulator)", partition: "ota_0", max_size: FIRMWARE_MAX,
        }),

        "POST firmware": ({ raw }) => {
            const img = inspectImage(raw);
            log(`web: firmware ${img.version} (${raw.length} bytes, built ${img.date}, IDF ${img.idf}) accepted. ` +
                "Simulated: the signature isn't checked and nothing is installed");
            simulateRestart();
            return { version: img.version, reboot: true };
        },

        "GET update/check": async () => {
            if (!updateManifest) return { configured: false };
            const m = await readManifest(updateManifest);
            return {
                configured: true, current: version, latest: m.version, available: isNewer(m.version, version),
                size: m.ota.size, notes_url: typeof m.notes_url === "string" && m.notes_url.startsWith("https://") ? m.notes_url : null,
            };
        },

        // The page sends the version the person confirmed, so a release published in between is never
        // installed unseen. The manifest is checked before the reply (409s); the download runs in the
        // background, as on the controller, and GET update/status follows it.
        "POST update/install": async ({ body }) => {
            if (!updateManifest) throw new HttpError(409, "Online updates aren't set up");
            if (typeof body.version !== "string") throw new HttpError(400, "Say which version to install");
            if (install.state === "installing" || install.state === "installed") {
                throw new HttpError(409, "A firmware install is already running or waiting for the restart");
            }
            const m = await readManifest(updateManifest);
            if (m.version !== body.version) throw new HttpError(409, `The available version is now ${m.version}. Check again.`);
            if (!isNewer(m.version, version)) throw new HttpError(409, `Already up to date (${version})`);
            if (m.ota.size > FIRMWARE_MAX) throw new HttpError(502, "The update is too big for this controller");
            install = { state: "installing", version: m.version, received: 0, total: m.ota.size };
            runInstall(m);
            return new Reply(202, { installing: true, version: m.version });
        },

        "GET update/status": () => {
            const { state, version: v, received, total, status, error } = install;
            if (state === "idle") return { state };
            return {
                state, version: v, received, total,
                ...(state === "installed" ? { reboot: true } : {}),
                ...(state === "failed" ? { status, error } : {}),
            };
        },

        "POST reboot": () => {
            simulateRestart();
            return {};
        },

        "POST factory-reset": async ({ body }) => {
            if (body.confirm !== "factory reset") throw new HttpError(400, "Confirm with “factory reset”");
            settings.reset();
            applyRelays();
            if (homekit) await homekit.reset();
            log("web: FACTORY RESET: settings, password and HomeKit pairing erased " +
                "(simulated: Matter pairings are kept; delete .state/N/matter to clear them)");
            simulateRestart();
            return {};
        },
    };

    function newSession(res) {
        const { token, csrf } = sessions.create();
        res.setHeader("Set-Cookie", `${COOKIE}=${token}; HttpOnly; SameSite=Strict; Path=/`);
        return { csrf };
    }

    // A restart loses every session (they live in RAM on the board) and stops the relays.
    function simulateRestart(delayMs = 500) {
        log("web: restarting (simulated: sessions dropped, relays off)");
        setTimeout(() => {
            sessions.clear();
            relays.allOff();
            install = { state: "idle" };
        }, delayMs).unref();
    }

    // The download half of POST update/install, after the reply.
    async function runInstall(m) {
        try {
            const buf = await fetchUpdateFile(updateManifest, m.ota.path);
            install.received = buf.length;
            const sha = createHash("sha256").update(buf).digest("hex");
            if (buf.length !== m.ota.size || sha !== m.ota.sha256) throw new HttpError(502, "The download was damaged (size or checksum wrong). Nothing was installed.");
            const img = inspectImage(buf);
            if (img.version !== m.version) throw new HttpError(502, `The image reports ${img.version}, not ${m.version}. Nothing was installed.`);
            log(`web: update ${m.version} downloaded (${buf.length} bytes, sha256 ok). ` +
                "Simulated: the signature isn't checked and nothing is installed");
            install.state = "installed";
            simulateRestart(3000);
        } catch (e) {
            install = { ...install, state: "failed", status: e.status ?? 502, error: e.message };
            log(`web: update failed: ${e.message}`);
        }
    }

    async function handle(req, res) {
        for (const [k, v] of Object.entries(SECURITY_HEADERS)) res.setHeader(k, v);
        const url = new URL(req.url, "http://x");

        if (req.method === "GET" && STATIC[url.pathname]) {
            const [file, type] = STATIC[url.pathname];
            res.writeHead(200, { "Content-Type": type, "Cache-Control": "no-cache" });
            return res.end(readFileSync(join(webRoot, file)));
        }
        if (!url.pathname.startsWith("/api/")) {
            res.writeHead(404, { "Content-Type": "text/plain" });
            return res.end("Not found");
        }

        res.setHeader("Cache-Control", "no-store");
        const path = url.pathname.slice(5);
        const route = routes[`${req.method} ${path}`];
        const send = (status, obj) => {
            res.writeHead(status, { "Content-Type": "application/json" });
            res.end(JSON.stringify(obj));
        };
        try {
            if (!route) throw new HttpError(404, "Unknown API");
            const token = cookieToken(req);
            const session = sessions.get(token);
            const open = path === "session" || path === "setup" || path === "login" || path === "remote/hello";
            const signed = path === "remote/status" || path === "remote/door"; // a remote key in place of a login
            if (!open && !signed && !session) throw new HttpError(401, "Log in first");
            if (!open && !signed && settings.data.admin === null) throw new HttpError(401, "Not set up");

            let body = {}, raw, remote;
            if (signed && req.method === "GET") {
                remote = remotes.verify(req, url.pathname, "");
                if (!remote) throw new HttpError(401, "Remote key or signature not accepted");
            }
            if (req.method === "POST") {
                const type = (req.headers["content-type"] || "").split(";")[0].trim();
                if (!open && !signed && !csrfOk(session, req.headers["x-csrf-token"])) throw new HttpError(403, "Missing or wrong CSRF token");
                if (path === "firmware") {
                    if (type !== "application/octet-stream") throw new HttpError(400, "Send the image as application/octet-stream");
                    raw = await readBody(req, FIRMWARE_MAX);
                } else {
                    if (type !== "application/json") throw new HttpError(400, "Send JSON");
                    const buf = await readBody(req, JSON_LIMIT);
                    if (signed) {
                        remote = remotes.verify(req, url.pathname, buf);
                        if (!remote) throw new HttpError(401, "Remote key or signature not accepted");
                    }
                    try {
                        body = buf.length ? JSON.parse(buf) : {};
                    } catch {
                        throw new HttpError(400, "Bad JSON");
                    }
                    if (typeof body !== "object" || body === null || Array.isArray(body)) throw new HttpError(400, "Expected a JSON object");
                }
            }
            const out = await route({ req, res, body, raw, session, token, remote });
            if (out instanceof Reply) send(out.status, out.body);
            else send(200, out);
        } catch (e) {
            if (e instanceof HttpError) return send(e.status, { error: e.message, ...e.extra });
            if (e instanceof ValidationError) return send(400, { error: e.message });
            log(`web: error on ${req.method} ${url.pathname}: ${e.stack || e}`);
            send(500, { error: "Internal error" });
        }
    }

    applyRelays();
    const server = createServer((req, res) => {
        handle(req, res).catch(e => {
            log(`web: ${e}`);
            if (!res.headersSent) res.writeHead(500);
            res.end();
        });
    });
    server.listen(port);
    return { close: () => server.close() };
}
