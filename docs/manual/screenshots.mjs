// Takes the web page screenshots for the manual from the simulator, with example values only.
// Needs Google Chrome, `npm ci` in sim/, and playwright-core where Node can find it.
import { chromium } from "playwright-core";
import { spawn } from "node:child_process";
import { mkdtempSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
const ROOT = fileURLToPath(new URL("../..", import.meta.url)).replace(/\/$/, ""), OUT = ROOT + "/docs/manual/img/";
const { qrMatrix } = await import(ROOT + "/sim/src/qr.js");
const state = mkdtempSync(join(tmpdir(), "rcman-"));
const sim = spawn(process.execPath, [ROOT + "/sim/src/index.js", "--instance", "47", "--no-homekit", "--no-matter", "--name", "Garage Door", "--travel", "20"],
    { env: { ...process.env, RC_SIM_STATE: state }, stdio: ["ignore", "pipe", "inherit"] });
await new Promise(r => sim.stdout.on("data", d => String(d).includes("Configuration page") && r()));
const B = "http://127.0.0.1:8127";
const browser = await chromium.launch({ executablePath: "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome" });
try {
    const page = await browser.newPage({ viewport: { width: 860, height: 1100 }, deviceScaleFactor: 2, colorScheme: "light" });
    const json = (route, body) => route.fulfill({ status: 200, contentType: "application/json", body: JSON.stringify(body) });
    let door = null;
    await page.route("**/api/status", async route => {
        const r = await route.fetch(); if (!r.ok()) return route.fulfill({ response: r });
        const s = await r.json();
        Object.assign(s.device, { name: "Garage Door", hostname: "relaycontrol-a1b2", ip: "192.168.1.50", mac: "AA:BB:CC:DD:A1:B2", version: "0.1.7", uptime_s: 93784, rssi: -58, free_heap: 156000, simulated: false });
        s.homekit.paired = true; s.matter.commissioned = true;
        Object.assign(s.door, { travel_s: 20, open_travel_s: 20, close_travel_s: 18 });
        if (door) Object.assign(s.door, door);
        json(route, s);
    });
    const ex = "EXAMPLE ONLY: scan the code on your own controller";
    await page.route("**/api/pairing", r => json(r, {
        homekit: { setup_code: "000-00-000", setup_uri: ex, qr: qrMatrix(ex), paired: false, controllers: 0 },
        matter: { manual_code: "00000000000", qr_payload: ex, qr: qrMatrix(ex), commissioned: true, window_open: false,
            fabrics: [{ index: 1, vendor_id: 0x1217, label: "" }], allow_open: true, type: "window" } }));
    await page.route("**/api/wifi", async r => r.request().method() === "GET"
        ? json(r, { ssid: "HomeNetwork", connected: true, ip: "192.168.1.50", rssi: -58, error: null, hostname: "relaycontrol-a1b2", name: "Garage Door" }) : r.continue());
    await page.route("**/api/remotes/add", r => json(r, { id: "0a1b2c3d", name: "Hall remote", code: "rc1-0a1b2c3d-" + "0123456789abcdef".repeat(4) }));
    await page.route("**/api/remotes", r => json(r, { remotes: [{ id: "0a1b2c3d", name: "Hall remote" }], max: 4 }));
    await page.route("**/api/firmware", async r => r.request().method() === "GET" ? r.fetch().then(async x => json(r, { ...(await x.json()), version: "0.1.7" })) : r.continue());
    await page.goto(B); await page.waitForSelector("#view-setup:not([hidden])");
    await page.locator("#setup-form").screenshot({ path: OUT + "web-first-password.png" });
    await page.fill("#setup-form [name=password]", "sim-test-pass"); await page.fill("#setup-form [name=confirm]", "sim-test-pass");
    await page.click("#setup-form button"); await page.waitForSelector("#door-card");
    await page.waitForTimeout(500);
    const tab = async (n, w = 500) => { await page.click(`[data-tab=${n}]`); await page.waitForTimeout(w); };
    const shot = (sel, f) => page.locator(sel).first().screenshot({ path: OUT + f });
    door = { state: "opening", target: "open", position: 42, sensors: true };
    await page.waitForTimeout(2500);
    await page.screenshot({ path: OUT + "web-control.png", clip: { x: 0, y: 0, width: 860, height: 760 } });
    door = null;
    await tab("relays");
    await page.selectOption("[name=door_closed_sensor]", "4"); await page.selectOption("[name=door_open_sensor]", "5");
    await page.fill("[name=door_open_travel_s]", "20"); await page.fill("[name=door_close_travel_s]", "18");
    const box = await page.locator("#relays-form h3").boundingBox(), form = await page.locator("#relays-form").boundingBox();
    await page.screenshot({ path: OUT + "web-door-settings.png", fullPage: true, clip: { x: form.x, y: box.y - 14, width: form.width, height: form.y + form.height - box.y + 14 } });
    await page.selectOption("[name=role_3]", "light"); await page.fill("[name=name_3]", "Garage light");
    await page.screenshot({ path: OUT + "web-relay-roles.png", fullPage: true, clip: { x: form.x, y: form.y, width: form.width, height: box.y - form.y - 6 } });
    await tab("wifi");
    await shot("#wifi-form", "web-wifi.png"); await shot("#device-form", "web-name.png");
    await tab("homekit"); await shot("#tab-homekit .card", "web-homekit.png");
    await tab("matter"); await shot("#tab-matter .card", "web-matter.png"); await shot("#matter-form", "web-matter-settings.png");
    await tab("security");
    await page.fill("#remote-form [name=name]", "Hall remote"); await page.click("#remote-form button"); await page.waitForTimeout(400);
    await page.locator("#tab-security > div.card").screenshot({ path: OUT + "web-remotes.png" });
} finally { await browser.close(); sim.kill(); }
