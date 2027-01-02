// API tests: start the simulator (no HomeKit/Matter, throwaway state) and check docs/API.md behaviour,
// security rules first. Run: npm test
import { test, before, after } from "node:test";
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { createHash } from "node:crypto";
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

import { isNewer } from "../src/web.js";
import { remoteSignature } from "../src/remotes.js";

const INSTANCE = 49;
const BASE = `http://127.0.0.1:${8080 + INSTANCE}`;
const here = dirname(fileURLToPath(import.meta.url));
let proc, stateDir, updDir;
let cookie = "", csrf = "";

// Polls GET update/status until the background install finishes.
async function installDone() {
    for (let i = 0; i < 50; i++) {
        const st = (await call("/api/update/status")).json;
        if (st.state !== "installing") return st;
        await new Promise(res => setTimeout(res, 50));
    }
    throw new Error("install didn't finish");
}

async function call(path, { body, method, headers = {}, auth = true, raw, type } = {}) {
    method ??= body === undefined && raw === undefined ? "GET" : "POST";
    const h = { ...headers };
    if (auth && cookie) h.Cookie = cookie;
    if (method === "POST") {
        h["Content-Type"] ??= type ?? (raw ? "application/octet-stream" : "application/json");
        if (auth && csrf && !("X-CSRF-Token" in h)) h["X-CSRF-Token"] = csrf;
    }
    const res = await fetch(BASE + path, { method, headers: h, body: raw ?? (method === "POST" ? JSON.stringify(body ?? {}) : undefined) });
    const text = await res.text();
    let json;
    try { json = JSON.parse(text); } catch { json = text; }
    return { status: res.status, json, headers: res.headers };
}

// A minimal ESP app image: header magic, then esp_app_desc_t with version and project name.
function fakeImage(version, project = "relaycontrol") {
    const img = Buffer.alloc(4096);
    img[0] = 0xe9;
    img.writeUInt32LE(0xabcd5432, 0x20);
    img.write(version, 0x20 + 16);
    img.write(project, 0x20 + 48);
    return img;
}

// A release as tools/package_release.sh lays it out: manifest.json with firmware.bin beside it.
function publish(version, { board = "esp32s3-relay-6ch", image = fakeImage(version) } = {}) {
    const sha256 = createHash("sha256").update(fakeImage(version)).digest("hex");
    writeFileSync(join(updDir, "firmware.bin"), image);
    writeFileSync(join(updDir, "manifest.json"), JSON.stringify({
        version, board, builds: [],
        ota: { path: "firmware.bin", size: 4096, sha256 },
        notes_url: `https://github.com/markab/RelayControl/releases/tag/v${version}`,
    }));
}

function takeSession(r) {
    const set = r.headers.get("set-cookie");
    cookie = set.split(";")[0];
    csrf = r.json.csrf;
}

before(async () => {
    stateDir = mkdtempSync(join(tmpdir(), "rcsim-"));
    updDir = join(stateDir, "release");
    mkdirSync(updDir);
    publish("0.2.0");
    proc = spawn(process.execPath, [join(here, "..", "src", "index.js"), "--instance", String(INSTANCE), "--no-homekit", "--no-matter",
        "--name", "Test Door", "--travel", "3", "--update-manifest", join(updDir, "manifest.json")], {
        env: { ...process.env, RC_SIM_STATE: stateDir },
        stdio: ["ignore", "pipe", "pipe"],
    });
    let out = "";
    await new Promise((resolve, reject) => {
        const t = setTimeout(() => reject(new Error(`sim didn't start:\n${out}`)), 10000);
        proc.stdout.on("data", d => {
            out += d;
            if (out.includes("Configuration page")) { clearTimeout(t); resolve(); }
        });
        proc.stderr.on("data", d => (out += d));
        proc.on("exit", c => reject(new Error(`sim exited ${c}:\n${out}`)));
    });
});

after(() => {
    proc?.kill();
    rmSync(stateDir, { recursive: true, force: true });
});

test("serves the page with security headers", async () => {
    const r = await fetch(BASE + "/");
    assert.equal(r.status, 200);
    assert.match(await r.text(), /<script src="app.js"/);
    assert.match(r.headers.get("content-security-policy"), /default-src 'self'/);
    assert.equal(r.headers.get("x-frame-options"), "DENY");
    assert.equal((await fetch(BASE + "/../package.json")).status, 404);
});

test("first run: only setup is possible", async () => {
    assert.equal((await call("/api/session")).json.state, "setup");
    assert.equal((await call("/api/status")).status, 401);
    assert.equal((await call("/api/login", { body: { password: "whatever1" } })).status, 409);
    assert.equal((await call("/api/setup", { body: { password: "short" } })).status, 400);
    const r = await call("/api/setup", { body: { password: "correct horse" } });
    assert.equal(r.status, 200);
    assert.match(r.headers.get("set-cookie"), /HttpOnly; SameSite=Strict/);
    takeSession(r);
    assert.equal((await call("/api/setup", { body: { password: "another one" } })).status, 409);
    const s = await call("/api/session");
    assert.equal(s.json.state, "ok");
    assert.equal(s.json.csrf, csrf);
});

test("changes need the CSRF token and JSON", async () => {
    assert.equal((await call("/api/identify", { body: {}, headers: { "X-CSRF-Token": "0".repeat(32) } })).status, 403);
    assert.equal((await call("/api/identify", { body: {}, headers: { "X-CSRF-Token": "" } })).status, 403);
    assert.equal((await call("/api/identify", { body: {}, type: "text/plain" })).status, 400);
    assert.equal((await call("/api/identify", { body: {}, auth: false })).status, 401);
    assert.equal((await call("/api/identify", { body: {} })).status, 200);
});

test("status, door and relay interlock", async () => {
    const s = (await call("/api/status")).json;
    assert.equal(s.device.name, "Test Door");
    assert.equal(s.device.simulated, true);
    assert.equal(s.door.enabled, true);
    assert.equal(s.door.state, "closed");
    assert.equal(s.relays.length, 6);
    assert.deepEqual(s.relays.slice(0, 2).map(r => r.role), ["door_open", "door_close"]);

    assert.equal((await call("/api/door", { body: { cmd: "sideways" } })).status, 400);
    assert.equal((await call("/api/door", { body: { cmd: "open" } })).status, 200);
    let st = (await call("/api/status")).json;
    assert.equal(st.door.state, "opening");
    assert.equal(st.relays[0].on, true, "open relay pulsing");

    // Door relays only pulse, and open/close are interlocked.
    assert.equal((await call("/api/relay", { body: { ch: 1, action: "on" } })).status, 409);
    const r = await call("/api/relay", { body: { ch: 2, action: "pulse" } });
    assert.equal(r.status, 409);
    assert.match(r.json.error, /interlock/);
    assert.equal((await call("/api/relay", { body: { ch: 1, action: "pulse", ms: 5000 } })).status, 409);
    assert.equal((await call("/api/door", { body: { cmd: "stop" } })).status, 200);

    // An unused relay can be switched for bring-up testing.
    assert.equal((await call("/api/relay", { body: { ch: 6, action: "on" } })).status, 200);
    st = (await call("/api/status")).json;
    assert.equal(st.relays[5].on, true);
    assert.equal((await call("/api/relay", { body: { ch: 6, action: "off" } })).status, 200);
    assert.equal((await call("/api/relay", { body: { ch: 7, action: "on" } })).status, 409);
});

test("remote access keys: signed, limited, no replays", async () => {
    // Without a key, and without a login to make one.
    assert.equal((await call("/api/remote/status", { auth: false })).status, 401);
    assert.equal((await call("/api/remote/hello", { body: { key: "00000000" }, auth: false })).status, 401);
    assert.equal((await call("/api/remotes/add", { body: { name: "Hall panel" }, auth: false })).status, 401);
    assert.equal((await call("/api/remotes/add", { body: { name: "" } })).status, 400);

    let r = await call("/api/remotes/add", { body: { name: "Hall panel" } });
    assert.equal(r.status, 200);
    assert.match(r.json.code, /^rc1-[0-9a-f]{8}-[0-9a-f]{64}$/);
    const [, id, secret] = r.json.code.split("-");
    assert.equal(r.json.id, id);
    // The list never shows the secret.
    assert.deepEqual((await call("/api/remotes")).json, { remotes: [{ id, name: "Hall panel" }], max: 4 });

    r = await call("/api/remote/hello", { body: { key: id }, auth: false });
    assert.equal(r.status, 200);
    assert.equal(r.json.seq, 0);
    assert.equal(r.json.name, "Test Door");
    const nonce = r.json.nonce;
    const signed = (path, seq, { body, sig, sign = body } = {}) => {
        const method = body === undefined ? "GET" : "POST";
        const text = body === undefined ? "" : JSON.stringify(body);
        const signText = sign === undefined ? "" : JSON.stringify(sign);
        return call(path, {
            auth: false, method, body,
            headers: { "X-RC-Key": id, "X-RC-Seq": String(seq), "X-RC-Sig": sig ?? remoteSignature(secret, nonce, seq, method, path, body === sign ? text : signText) },
        });
    };

    // Status: the door only, nothing about relays, Wi-Fi or pairings.
    r = await signed("/api/remote/status", 1);
    assert.equal(r.status, 200);
    assert.deepEqual(Object.keys(r.json).sort(), ["door", "name", "version"]);
    assert.equal(r.json.door.enabled, true);
    // The same request again is a replay.
    assert.equal((await signed("/api/remote/status", 1)).status, 401);
    // A forged signature is refused and doesn't use the number up.
    assert.equal((await signed("/api/remote/status", 2, { sig: "0".repeat(64) })).status, 401);
    // The body is signed too: a signature for "stop" doesn't open the door.
    assert.equal((await signed("/api/remote/door", 2, { body: { cmd: "open" }, sign: { cmd: "stop" } })).status, 401);

    r = await signed("/api/remote/door", 2, { body: { cmd: "close" } });
    assert.equal(r.status, 200);
    assert.equal((await signed("/api/remote/door", 3, { body: { cmd: "sideways" } })).status, 400);
    assert.equal((await signed("/api/remote/door", 4, { body: { cmd: "stop" } })).status, 200);
    assert.equal((await call("/api/remote/hello", { body: { key: id }, auth: false })).json.seq, 4);
    assert.equal((await signed("/api/remote/status", 3)).status, 401); // older than the last accepted

    // The key opens nothing else.
    assert.equal((await signed("/api/status", 5)).status, 401);
    assert.equal((await signed("/api/relay", 5, { body: { ch: 6, action: "on" } })).status, 401);
    assert.equal((await signed("/api/remotes/add", 5, { body: { name: "Another" } })).status, 401);

    // At most four, and a removed key stops working at once.
    for (const name of ["Two", "Three", "Four"]) assert.equal((await call("/api/remotes/add", { body: { name } })).status, 200);
    assert.equal((await call("/api/remotes/add", { body: { name: "Five" } })).status, 409);
    assert.equal((await call("/api/remotes/remove", { body: { id } })).status, 200);
    assert.equal((await call("/api/remotes/remove", { body: { id } })).status, 404);
    assert.equal((await signed("/api/remote/status", 5)).status, 401);
    assert.equal((await call("/api/remote/hello", { body: { key: id }, auth: false })).status, 401);
    assert.equal((await call("/api/remotes")).json.remotes.length, 3);
});

test("relay roles are validated and saved", async () => {
    const cfg = (await call("/api/relays/config")).json;
    assert.ok(Array.isArray(cfg.sensor_gpio_options));
    const bad = structuredClone(cfg);
    bad.channels[1].role = "unused"; // door without a close relay
    assert.equal((await call("/api/relays/config", { body: bad })).status, 400);
    const unnamed = structuredClone(cfg);
    unnamed.channels[2].role = "light";
    assert.match((await call("/api/relays/config", { body: unnamed })).json.error, /name/);

    const good = structuredClone(cfg);
    delete good.sensor_gpio_options;
    good.channels[2] = { ch: 3, role: "momentary", name: "Gate", pulse_ms: 1000 };
    good.door.open_travel_s = 15;
    good.door.close_travel_s = 12;
    const r = await call("/api/relays/config", { body: good });
    assert.equal(r.status, 200);
    assert.equal(r.json.repair_hint, true);
    const back = (await call("/api/relays/config")).json;
    assert.equal(back.channels[2].name, "Gate");
    assert.equal(back.door.open_travel_s, 15);
    assert.equal(back.door.close_travel_s, 12);
    assert.equal(back.door.travel_s, 15); // the longer
    const st = (await call("/api/status")).json.door;
    assert.deepEqual([st.travel_s, st.open_travel_s, st.close_travel_s], [15, 15, 12]);
    const saveDoor = door => call("/api/relays/config", { body: { ...good, door } });
    assert.match((await saveDoor({ ...good.door, open_travel_s: 2 })).json.error, /open/);
    assert.match((await saveDoor({ ...good.door, close_travel_s: 121 })).json.error, /close/);
    // Settings or a page from before 0.1.7 have the one time, used both ways.
    const { open_travel_s, close_travel_s, ...one } = good.door;
    assert.equal((await saveDoor({ ...one, travel_s: 25 })).status, 200);
    const both = (await call("/api/relays/config")).json.door;
    assert.deepEqual([both.travel_s, both.open_travel_s, both.close_travel_s], [25, 25, 25]);
    assert.equal((await saveDoor(good.door)).status, 200);
    // Momentary relays only pulse.
    assert.equal((await call("/api/relay", { body: { ch: 3, action: "on" } })).status, 409);
    assert.equal((await call("/api/relay", { body: { ch: 3, action: "pulse" } })).status, 200);
});

test("door sensors: GPIO, magnet, travel and debounce", async () => {
    const cfg = (await call("/api/relays/config")).json;
    delete cfg.sensor_gpio_options;
    // Defaults: present, 50 ms, as the firmware.
    assert.equal(cfg.door.closed_sensor_active, "present");
    assert.equal(cfg.door.open_sensor_active, "present");
    assert.equal(cfg.door.sensor_debounce_ms, 50);
    assert.equal(cfg.door.closed_sensor_travel, "stops");
    assert.equal(cfg.door.open_sensor_travel, "stops");

    const set = door => call("/api/relays/config", { body: { ...cfg, door: { ...cfg.door, ...door } } });
    assert.equal((await set({ closed_sensor_gpio: 3 })).status, 400); // not offered
    assert.match((await set({ closed_sensor_gpio: 4, open_sensor_gpio: 4 })).json.error, /different/);
    assert.equal((await set({ closed_sensor_active: "sometimes" })).status, 400);
    assert.match((await set({ open_sensor_travel: "bounces" })).json.error, /Open sensor/);
    assert.equal((await set({ sensor_debounce_ms: 5 })).status, 400);
    assert.equal((await set({ sensor_debounce_ms: 501 })).status, 400);
    assert.equal((await set({ sensor_debounce_ms: 12.5 })).status, 400);

    assert.equal((await set({ closed_sensor_gpio: 4, open_sensor_gpio: 5, open_sensor_active: "absent", open_sensor_travel: "passes", sensor_debounce_ms: 120 })).status, 200);
    let back = (await call("/api/relays/config")).json.door;
    assert.equal(back.closed_sensor_gpio, 4);
    assert.equal(back.open_sensor_gpio, 5);
    assert.equal(back.closed_sensor_active, "present");
    assert.equal(back.open_sensor_active, "absent");
    assert.equal(back.closed_sensor_travel, "stops"); // each switch has its own
    assert.equal(back.open_sensor_travel, "passes");
    assert.equal((await set({ closed_sensor_travel: "passes" })).status, 200);
    assert.equal((await call("/api/relays/config")).json.door.closed_sensor_travel, "passes");
    assert.equal((await call("/api/relays/config")).json.door.open_sensor_travel, "stops");
    assert.equal((await set({ closed_sensor_gpio: 4, open_sensor_gpio: 5, sensor_debounce_ms: 120 })).status, 200);
    assert.equal(back.sensor_debounce_ms, 120);
    let st = (await call("/api/status")).json.door;
    assert.equal(st.sensors, true);
    assert.equal(st.closed_sensor_contact, st.state === "closed");
    assert.equal(st.open_sensor_contact, st.state === "open");
    assert.equal((await set({ closed_sensor_gpio: 4, open_sensor_gpio: null })).status, 200);
    st = (await call("/api/status")).json.door;
    assert.equal(typeof st.closed_sensor_contact, "boolean");
    assert.equal(st.open_sensor_contact, null); // not fitted
    const contact = st.closed_sensor_contact;
    assert.equal((await set({ closed_sensor_gpio: 4, closed_sensor_active: "absent" })).status, 200);
    assert.equal((await call("/api/status")).json.door.closed_sensor_contact, !contact); // the contact itself, not its meaning

    // A page from before 0.1.4 leaves the new fields out: they go back to the defaults.
    const old = structuredClone(cfg);
    for (const k of ["closed_sensor_active", "open_sensor_active", "closed_sensor_travel", "open_sensor_travel", "sensor_debounce_ms"]) delete old.door[k];
    assert.equal((await call("/api/relays/config", { body: old })).status, 200);
    back = (await call("/api/relays/config")).json.door;
    assert.equal(back.open_sensor_active, "present");
    assert.equal(back.open_sensor_travel, "stops");
    assert.equal(back.sensor_debounce_ms, 50);
    assert.equal(back.closed_sensor_gpio, null);
});

test("Wi-Fi and device name", async () => {
    assert.equal((await call("/api/wifi", { body: { ssid: "" } })).status, 400);
    assert.equal((await call("/api/wifi", { body: { ssid: "X", password: "short" } })).status, 400);
    assert.equal((await call("/api/wifi", { body: { ssid: "Garage AP", password: "longenough" } })).json.reconnecting, true);
    assert.equal((await call("/api/wifi")).json.ssid, "Garage AP");
    // A name ending in a space is kept whole: trimming it made a real network unjoinable.
    assert.equal((await call("/api/wifi", { body: { ssid: "Garage AP ", password: "longenough" } })).json.reconnecting, true);
    assert.equal((await call("/api/wifi")).json.ssid, "Garage AP ");
    assert.equal((await call("/api/device", { body: { hostname: "-bad" } })).status, 400);
    assert.equal((await call("/api/device", { body: { name: "Garage Left", hostname: "garage-left" } })).status, 200);
    const w = (await call("/api/wifi")).json;
    assert.equal(w.name, "Garage Left");
    assert.equal(w.hostname, "garage-left");
});

test("pairing with HomeKit and Matter off", async () => {
    const p = (await call("/api/pairing")).json;
    assert.equal(p.homekit, null);
    assert.equal(p.matter, null);
    assert.equal((await call("/api/homekit/reset", { body: {} })).status, 409);
});

test("firmware upload checks the image", async () => {
    assert.equal((await call("/api/firmware", { raw: Buffer.from("not firmware") })).status, 400);
    assert.equal((await call("/api/firmware", { raw: Buffer.alloc(10), headers: { "X-CSRF-Token": "x" } })).status, 403);
    const img = Buffer.alloc(4096);
    img[0] = 0xe9;
    img.writeUInt32LE(0xabcd5432, 0x20);
    img.write("0.2.0", 0x20 + 16);
    img.write("someotherapp", 0x20 + 48);
    assert.match((await call("/api/firmware", { raw: img })).json.error, /someotherapp/);
    img.fill(0, 0x20 + 48, 0x20 + 80);
    img.write("relaycontrol", 0x20 + 48);
    const r = await call("/api/firmware", { raw: img });
    assert.equal(r.status, 200);
    assert.equal(r.json.version, "0.2.0");
    await new Promise(res => setTimeout(res, 700)); // simulated restart drops sessions
    assert.equal((await call("/api/status")).status, 401);
});

test("versions compare as numbers", () => {
    assert.ok(isNewer("0.10.0", "0.9.0"));
    assert.ok(isNewer("1.0.0", "0.99.99"));
    assert.ok(isNewer("0.0.2", "0.0.1-sim"));
    assert.ok(!isNewer("0.0.1", "0.0.1-sim"));
    assert.ok(!isNewer("0.2.0", "0.2.0"));
});

test("online update: check, guards, install", async () => {
    takeSession(await call("/api/login", { body: { password: "correct horse" }, auth: false }));

    const c = (await call("/api/update/check")).json;
    assert.deepEqual([c.configured, c.latest, c.available], [true, "0.2.0", true]);
    assert.match(c.notes_url, /releases\/tag\/v0\.2\.0$/);

    // Only the version the person confirmed is installed.
    assert.equal((await call("/api/update/install", { body: { version: "0.1.9" } })).status, 409);
    assert.equal((await call("/api/update/install", { body: {}, headers: { "X-CSRF-Token": "0".repeat(32) } })).status, 403);

    publish("0.2.0", { board: "some-other-board" });
    assert.match((await call("/api/update/check")).json.error, /some-other-board/);

    assert.deepEqual((await call("/api/update/status")).json, { state: "idle" });
    publish("0.2.0", { image: fakeImage("0.2.1") }); // doesn't match the manifest's checksum
    let r = await call("/api/update/install", { body: { version: "0.2.0" } });
    assert.equal(r.status, 202);
    let st = await installDone();
    assert.equal(st.state, "failed");
    assert.equal(st.status, 502);
    assert.match(st.error, /damaged/);

    publish("0.0.1");
    assert.equal((await call("/api/update/check")).json.available, false);
    assert.equal((await call("/api/update/install", { body: { version: "0.0.1" } })).status, 409);

    publish("0.2.0");
    r = await call("/api/update/install", { body: { version: "0.2.0" } });
    assert.equal(r.status, 202);
    assert.deepEqual(r.json, { installing: true, version: "0.2.0" });
    st = await installDone();
    assert.equal(st.state, "installed");
    assert.equal(st.reboot, true);
    // One install at a time, until the restart.
    assert.equal((await call("/api/update/install", { body: { version: "0.2.0" } })).status, 409);
    await new Promise(res => setTimeout(res, 3300)); // simulated restart drops sessions
    assert.equal((await call("/api/status")).status, 401);
});

test("login throttling, password change and logout", async () => {
    assert.equal((await call("/api/login", { body: { password: "wrong one" }, auth: false })).status, 401);
    let r = await call("/api/login", { body: { password: "correct horse" }, auth: false });
    assert.equal(r.status, 200);
    takeSession(r);

    assert.equal((await call("/api/password", { body: { current: "nope nope", new: "new password" } })).status, 400);
    assert.equal((await call("/api/password", { body: { current: "correct horse", new: "new password" } })).status, 200);
    assert.equal((await call("/api/logout", { body: {} })).status, 200);
    assert.equal((await call("/api/status")).status, 401);

    for (let i = 0; i < 4; i++) {
        assert.equal((await call("/api/login", { body: { password: `wrong ${i}xx` }, auth: false })).status, 401);
    }
    r = await call("/api/login", { body: { password: "wrong againx" }, auth: false });
    assert.equal(r.status, 429);
    assert.ok(r.json.retry_after_s > 0);
    // Even the right password is refused while locked out.
    assert.equal((await call("/api/login", { body: { password: "new password" }, auth: false })).status, 429);
});
