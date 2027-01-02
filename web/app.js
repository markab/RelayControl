// RelayControl configuration page. Plain JS, no dependencies: the board serves this file gzipped.
// API contract: docs/API.md. The simulator (sim/src/web.js) implements the same API.
"use strict";

const $ = (sel, root = document) => root.querySelector(sel);
const $$ = (sel, root = document) => [...root.querySelectorAll(sel)];

let csrf = null;
let status = null;
let tab = "control";
let pollTimer = null;
let relayCfg = null; // last loaded relay config, for Revert

// ---------- API ----------
class ApiError extends Error {
    constructor(status, body) {
        super(body?.error || `HTTP ${status}`);
        this.status = status;
        this.body = body;
    }
}

async function api(path, body, { method, raw, onProgress } = {}) {
    method = method || (body === undefined ? "GET" : "POST");
    if (raw) return upload(path, raw, onProgress);
    const headers = {};
    if (method !== "GET") {
        headers["Content-Type"] = "application/json";
        if (csrf) headers["X-CSRF-Token"] = csrf;
    }
    const res = await fetch(`/api/${path}`, {
        method, headers, credentials: "same-origin",
        body: method === "GET" ? undefined : JSON.stringify(body ?? {}),
    });
    const data = res.status === 204 ? {} : await res.json().catch(() => ({}));
    if (res.status === 401 && path !== "login") {
        csrf = null;
        start();
        throw new ApiError(401, { error: "Logged out" });
    }
    if (!res.ok) throw new ApiError(res.status, data);
    return data;
}

// File upload with progress (fetch has no upload progress).
function upload(path, file, onProgress) {
    return new Promise((resolve, reject) => {
        const xhr = new XMLHttpRequest();
        xhr.open("POST", `/api/${path}`);
        xhr.setRequestHeader("Content-Type", "application/octet-stream");
        xhr.setRequestHeader("X-CSRF-Token", csrf);
        xhr.upload.onprogress = e => e.lengthComputable && onProgress?.(e.loaded / e.total);
        xhr.onload = () => {
            let data = {};
            try { data = JSON.parse(xhr.responseText); } catch { /* empty */ }
            xhr.status >= 200 && xhr.status < 300 ? resolve(data) : reject(new ApiError(xhr.status, data));
        };
        xhr.onerror = () => reject(new ApiError(0, { error: "Connection lost" }));
        xhr.send(file);
    });
}

// ---------- helpers ----------
let toastTimer;
function toast(msg, error = false) {
    const t = $("#toast");
    t.textContent = msg;
    t.className = error ? "error" : "";
    t.hidden = false;
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => (t.hidden = true), error ? 6000 : 3000);
}

function el(tag, attrs = {}, ...children) {
    const e = document.createElement(tag);
    for (const [k, v] of Object.entries(attrs)) {
        if (v === undefined || v === null || v === false) continue;
        if (k === "class") e.className = v;
        else if (k.startsWith("on")) e.addEventListener(k.slice(2), v);
        else if (k in e && typeof v !== "string") e[k] = v;
        else e.setAttribute(k, v === true ? "" : v);
    }
    for (const c of children.flat()) if (c != null && c !== false) e.append(c);
    return e;
}

function facts(dl, rows) {
    dl.replaceChildren(...rows.filter(Boolean).flatMap(([k, v]) => [el("dt", {}, k), el("dd", {}, v ?? "—")]));
}

function formError(form, msg = "") {
    $(".form-error", form).textContent = msg;
}

// Run an action for a form/button: disables it while busy, shows errors.
async function busy(target, fn) {
    const btns = target.tagName === "FORM" ? $$("button", target) : [target];
    btns.forEach(b => (b.disabled = true));
    if (target.tagName === "FORM") formError(target);
    try {
        return await fn();
    } catch (e) {
        if (e.status === 401) return;
        if (target.tagName === "FORM") formError(target, e.message);
        else toast(e.message, true);
    } finally {
        btns.forEach(b => (b.disabled = false));
    }
}

function uptime(s) {
    const d = Math.floor(s / 86400), h = Math.floor((s % 86400) / 3600), m = Math.floor((s % 3600) / 60);
    return d ? `${d}d ${h}h ${m}m` : h ? `${h}h ${m}m` : `${m}m ${s % 60}s`;
}

function signal(rssi) {
    if (rssi == null) return "—";
    const q = rssi >= -55 ? "excellent" : rssi >= -67 ? "good" : rssi >= -75 ? "fair" : "weak";
    return `${rssi} dBm (${q})`;
}

const DOOR_LABEL = { closed: "Closed", opening: "Opening", open: "Open", closing: "Closing", stopped: "Stopped" };
const ROLE_LABEL = {
    door_open: "Door: open / up",
    door_close: "Door: close / down",
    momentary: "Momentary button",
    switch: "Switch",
    light: "Light",
    unused: "Unused",
};

// What each role becomes, under its menu on the Relays tab.
const ROLE_HELP = {
    door_open: "Opens the garage door. With a “Door: close” relay it makes one Garage Door in Apple Home and an open/close cover in Alexa.",
    door_close: "Closes the garage door. Pairs with the “Door: open” relay.",
    momentary: "Clicks on for its pulse, then off: a gate or another opener. A switch that turns itself off in both apps.",
    switch: "Stays on until turned off. A switch in Apple Home, a plug in Alexa.",
    light: "Stays on until turned off. A light in both apps.",
    unused: "Never switches on, and isn't shown in the apps.",
};

// Says which relays drive the door, or that there's none, and greys out the door
// settings when they do nothing.
function syncDoorStatus() {
    const f = $("#relays-form");
    const chans = (relayCfg?.channels || []).map(c => c.ch);
    const withRole = role => chans.filter(ch => f[`role_${ch}`]?.value === role);
    const open = withRole("door_open"), close = withRole("door_close");
    let text, ok = false;
    if (!open.length && !close.length) {
        text = "No relay is set to a door job, so there's no garage door and these settings aren't used.";
    } else if (open.length === 1 && close.length === 1) {
        text = `The door opens with Relay ${open[0]} and closes with Relay ${close[0]}.`;
        ok = true;
    } else {
        text = "A door needs exactly one relay set to “Door: open / up” and one to “Door: close / down”.";
    }
    const s = $("#door-status");
    s.textContent = text;
    s.className = ok ? "small" : "small muted";
    $("#door-fields").disabled = !ok;
}

// QR matrix from the device → SVG. rows[y][x] === "1" is dark.
function qrSvg(qr) {
    const NS = "http://www.w3.org/2000/svg";
    const svg = document.createElementNS(NS, "svg");
    const q = 2; // quiet zone, the card padding adds more
    svg.setAttribute("viewBox", `0 0 ${qr.size + 2 * q} ${qr.size + 2 * q}`);
    svg.setAttribute("shape-rendering", "crispEdges");
    let d = "";
    qr.rows.forEach((row, y) => {
        for (let x = 0; x < row.length; x++) if (row[x] === "1") d += `M${x + q} ${y + q}h1v1h-1z`;
    });
    const path = document.createElementNS(NS, "path");
    path.setAttribute("d", d);
    path.setAttribute("fill", "#000");
    svg.append(path);
    return svg;
}

// ---------- session / views ----------
const views = { setup: $("#view-setup"), login: $("#view-login"), app: $("#view-app") };

// The set-up and login forms are in the page only while in use. Left in, even hidden, they
// make password managers offer to save a password when any other form is submitted.
function show(view) {
    for (const v of ["setup", "login"]) {
        if (v !== view) views[v].remove();
        else if (!views[v].isConnected) views.app.before(views[v]);
    }
    for (const v in views) views[v].hidden = v !== view;
}

// Not on phones and tablets: iOS offers saved passwords when a field is tapped, which it
// may not do if the page has already put the focus there.
function focusPassword(form) {
    if (!matchMedia("(pointer: coarse)").matches) $("[type=password]", form).focus();
}

function setNames(name) {
    for (const v of Object.values(views)) $$(".dev-name", v).forEach(e => (e.textContent = name));
    document.title = name;
}

async function start() {
    stopPolling();
    let s;
    try {
        s = await api("session");
    } catch {
        show("login");
        formError($("#login-form"), "Can't reach the controller. Retrying…");
        setTimeout(start, 3000);
        return;
    }
    setNames(s.name || "RelayControl");
    if (s.state === "setup") {
        show("setup");
        focusPassword($("#setup-form"));
    } else if (s.state === "login") {
        show("login");
        focusPassword($("#login-form"));
    } else {
        csrf = s.csrf;
        show("app");
        selectTab(location.hash.slice(1) || tab);
        startPolling();
    }
}

$("#setup-form").addEventListener("submit", e => {
    e.preventDefault();
    const f = e.target;
    if (f.password.value !== f.confirm.value) return formError(f, "The passwords don't match.");
    busy(f, async () => {
        const r = await api("setup", { password: f.password.value });
        csrf = r.csrf;
        f.reset();
        start();
    });
});

$("#login-form").addEventListener("submit", e => {
    e.preventDefault();
    const f = e.target;
    busy(f, async () => {
        try {
            const r = await api("login", { password: f.password.value });
            csrf = r.csrf;
            f.reset();
            start();
        } catch (err) {
            f.password.select();
            if (err.status === 429) throw new Error(`Too many attempts. Try again in ${err.body.retry_after_s} s.`);
            if (err.status === 401) throw new Error("Wrong password.");
            throw err;
        }
    });
});

$("#btn-logout").addEventListener("click", async () => {
    await api("logout", {}).catch(() => {});
    csrf = null;
    start();
});

$("#btn-identify").addEventListener("click", e =>
    busy(e.target, async () => {
        await api("identify", {});
        toast("Identifying: LED blinking and buzzer beeping");
    }));

// ---------- tabs ----------
const tabLoaders = {
    control: () => {},
    relays: loadRelays,
    wifi: loadWifi,
    homekit: loadPairing,
    matter: loadPairing,
    firmware: loadFirmware,
    security: loadRemotes,
};

function selectTab(name) {
    if (!tabLoaders[name]) name = "control";
    tab = name;
    $$(".tabs [role=tab]").forEach(b => b.setAttribute("aria-selected", String(b.dataset.tab === name)));
    $$(".tab").forEach(s => (s.hidden = s.id !== `tab-${name}`));
    history.replaceState(null, "", `#${name}`);
    tabLoaders[name]()?.catch?.(e => e.status !== 401 && toast(e.message, true));
}
$$(".tabs [role=tab]").forEach(b => b.addEventListener("click", () => selectTab(b.dataset.tab)));
window.addEventListener("hashchange", () => {
    const want = location.hash.slice(1);
    if (csrf && want !== tab) selectTab(want);
});

// ---------- status polling (header + control tab) ----------
function startPolling() {
    stopPolling();
    const tick = async () => {
        try {
            status = await api("status");
            renderStatus();
        } catch (e) {
            if (e.status === 401) return;
            $("#dev-meta").textContent = "Connection lost, retrying…";
        }
        if (csrf) pollTimer = setTimeout(tick, document.hidden ? 10000 : tab === "control" ? 1000 : 4000);
    };
    tick();
}
function stopPolling() {
    clearTimeout(pollTimer);
    pollTimer = null;
}
document.addEventListener("visibilitychange", () => !document.hidden && csrf && startPolling());

function renderStatus() {
    const { device: d, door, relays } = status;
    setNames(d.name);
    $("#dev-meta").textContent =
        `${d.hostname}.local · ${d.ip} · v${d.version}${d.simulated ? " · simulated" : ""}`;

    // door
    $("#door-card").hidden = !door.enabled;
    $("#door-none").hidden = door.enabled;
    if (door.enabled) {
        const pill = $("#door-state");
        pill.textContent = door.obstruction ? "Obstructed" : DOOR_LABEL[door.state] ?? door.state;
        pill.className = "pill " + (door.obstruction ? "warn"
            : door.state === "opening" || door.state === "closing" ? "move"
            : door.state === "closed" ? "ok" : "");
        $("#door-bar").style.width = `${door.position}%`;
        const moving = door.state === "opening" || door.state === "closing";
        $("#door-detail").textContent = `${door.position}% open` +
            (moving ? ` · heading ${door.target}` : "") + ` · opens in ${door.open_travel_s} s, closes in ${door.close_travel_s} s`;
        $("#door-nosensor").hidden = door.sensors;
        // The switches as they read now, apart from the state worked out above. Both on can't be right.
        const reeds = [["closed", door.closed_sensor_on], ["open", door.open_sensor_on]].filter(([, on]) => on != null);
        const reedPill = $("#door-reeds");
        reedPill.hidden = !reeds.length;
        reedPill.textContent = "Reeds: " + reeds.map(([end, on]) => `${end} ${on ? "on" : "off"}`).join(" · ");
        reedPill.className = "pill " + (door.closed_sensor_on && door.open_sensor_on ? "warn" : "");
    }

    // relays
    const list = $("#relay-list");
    if (list.childElementCount !== relays.length || list.dataset.sig !== relaySig(relays)) {
        list.dataset.sig = relaySig(relays);
        list.replaceChildren(...relays.map(relayRow));
    }
    for (const r of relays) {
        const li = $(`[data-ch="${r.ch}"]`, list);
        $(".dot", li).classList.toggle("on", r.on);
        const t = $("[data-act=toggle]", li);
        if (t) t.textContent = r.on ? "Turn off" : "Turn on";
    }

    facts($("#device-facts"), [
        ["Name", d.name],
        ["Hostname", `${d.hostname}.local`],
        ["IP address", d.ip],
        ["MAC", d.mac],
        ["Wi‑Fi signal", signal(d.rssi)],
        ["Uptime", uptime(d.uptime_s)],
        ["Firmware", d.version],
        ["Free memory", d.free_heap != null ? `${Math.round(d.free_heap / 1024)} KB` : null],
        ["Apple Home", status.homekit.paired ? "Paired" : "Not paired"],
        ["Matter", status.matter.commissioned ? "Paired" : "Not paired"],
    ]);
}

const relaySig = relays => relays.map(r => `${r.ch}:${r.role}:${r.name}`).join("|");

function relayRow(r) {
    const isDoor = r.role === "door_open" || r.role === "door_close";
    const latching = r.role === "switch" || r.role === "light";
    const pulse = ms => () => relayCmd(r.ch, { action: "pulse", ms });
    return el("li", { "data-ch": r.ch },
        el("span", { class: "dot" }),
        el("span", { class: "label" }, `Relay ${r.ch}`,
            el("small", {}, ROLE_LABEL[r.role] + (r.name ? ` · ${r.name}` : ""))),
        isDoor || r.role === "momentary" || r.role === "unused"
            ? el("button", { type: "button", class: "small", onclick: pulse() }, "Pulse")
            : null,
        latching || r.role === "unused"
            ? el("button", { type: "button", class: "small", "data-act": "toggle",
                onclick: () => relayCmd(r.ch, { action: status.relays.find(x => x.ch === r.ch)?.on ? "off" : "on" }) },
                "Turn on")
            : null,
    );
}

async function relayCmd(ch, body) {
    try {
        await api("relay", { ch, ...body });
        status = await api("status");
        renderStatus();
    } catch (e) {
        if (e.status !== 401) toast(e.message, true);
    }
}

$$("[data-door]").forEach(b =>
    b.addEventListener("click", () =>
        busy(b, async () => {
            await api("door", { cmd: b.dataset.door });
            status = await api("status");
            renderStatus();
        })));

// ---------- relays tab ----------
async function loadRelays() {
    relayCfg = await api("relays/config");
    renderRelays(relayCfg);
}

function renderRelays(cfg) {
    const f = $("#relays-form");
    formError(f);
    $("#relays-rows").replaceChildren(...cfg.channels.map(c => {
        const role = el("select", { name: `role_${c.ch}`, "aria-label": `Relay ${c.ch} role` },
            Object.entries(ROLE_LABEL).map(([v, label]) => el("option", { value: v, selected: v === c.role }, label)));
        const name = el("input", { name: `name_${c.ch}`, maxlength: "32", value: c.name, "aria-label": `Relay ${c.ch} name` });
        const pulse = el("input", { type: "number", name: `pulse_${c.ch}`, min: "100", max: "10000", step: "50",
            value: String(c.pulse_ms), "aria-label": `Relay ${c.ch} pulse length` });
        const help = el("span", { class: "role-help" });
        const na = el("span", { class: "na", title: "Only momentary buttons use their own pulse; the door has its own below." }, "—");
        const sync = () => {
            const r = role.value;
            name.disabled = r === "unused" || r.startsWith("door_");
            name.placeholder = name.disabled ? "" : "Required";
            pulse.hidden = pulse.disabled = r !== "momentary";
            na.hidden = !pulse.hidden;
            help.textContent = ROLE_HELP[r] || "";
        };
        role.addEventListener("change", () => { sync(); syncDoorStatus(); });
        sync();
        return el("tr", {},
            el("td", {}, `Relay ${c.ch}`, c.ch >= 5 ? el("span", { class: "warn-note" }, "Boot pin: may click at power-up") : null),
            el("td", { "data-label": "Role" }, role, help),
            el("td", { "data-label": "Name in apps" }, name),
            el("td", { "data-label": "Pulse (ms)" }, pulse, na));
    }));
    const d = cfg.door;
    f.door_pulse_ms.value = d.pulse_ms;
    f.door_open_travel_s.value = d.open_travel_s;
    f.door_close_travel_s.value = d.close_travel_s;
    f.door_stop_mode.value = d.stop_mode;
    for (const [field, key] of [["door_closed_sensor", "closed_sensor_gpio"], ["door_open_sensor", "open_sensor_gpio"]]) {
        f[field].replaceChildren(
            el("option", { value: "" }, "Not fitted"),
            ...(cfg.sensor_gpio_options || []).map(g => el("option", { value: String(g), selected: g === d[key] }, `GPIO ${g}`)));
        f[field].value = d[key] == null ? "" : String(d[key]);
    }
    f.door_closed_active.value = d.closed_sensor_active ?? "present";
    f.door_open_active.value = d.open_sensor_active ?? "present";
    f.door_closed_travel.value = d.closed_sensor_travel ?? "stops";
    f.door_open_travel.value = d.open_sensor_travel ?? "stops";
    f.door_debounce_ms.value = d.sensor_debounce_ms ?? 50;
    syncDoorStatus();
    syncSensors();
}

// A sensor's settings only mean something once it has a GPIO; warn about the choices that can wrongly show closed.
function syncSensors() {
    const f = $("#relays-form");
    const closed = f.door_closed_sensor.value !== "", open = f.door_open_sensor.value !== "";
    f.door_closed_active.disabled = f.door_closed_travel.disabled = !closed;
    f.door_open_active.disabled = f.door_open_travel.disabled = !open;
    $("#sensor-passes-warning").hidden = !(closed && f.door_closed_travel.value === "passes");
    f.door_debounce_ms.disabled = !closed && !open;
    $("#sensor-absent-warning").hidden =
        !((closed && f.door_closed_active.value === "absent") || (open && f.door_open_active.value === "absent"));
}
for (const n of ["door_closed_sensor", "door_open_sensor", "door_closed_active", "door_open_active", "door_closed_travel"]) {
    $("#relays-form")[n].addEventListener("change", syncSensors);
}

$("#relays-revert").addEventListener("click", () => relayCfg && renderRelays(relayCfg));

$("#relays-form").addEventListener("submit", e => {
    e.preventDefault();
    const f = e.target;
    const gpio = v => (v === "" ? null : Number(v));
    const body = {
        channels: relayCfg.channels.map(c => ({
            ch: c.ch,
            role: f[`role_${c.ch}`].value,
            name: f[`name_${c.ch}`].value.trim(),
            pulse_ms: Number(f[`pulse_${c.ch}`].value),
        })),
        door: {
            pulse_ms: Number(f.door_pulse_ms.value),
            open_travel_s: Number(f.door_open_travel_s.value),
            close_travel_s: Number(f.door_close_travel_s.value),
            stop_mode: f.door_stop_mode.value,
            closed_sensor_gpio: gpio(f.door_closed_sensor.value),
            open_sensor_gpio: gpio(f.door_open_sensor.value),
            closed_sensor_active: f.door_closed_active.value,
            open_sensor_active: f.door_open_active.value,
            closed_sensor_travel: f.door_closed_travel.value,
            open_sensor_travel: f.door_open_travel.value,
            sensor_debounce_ms: Number(f.door_debounce_ms.value),
        },
    };
    busy(f, async () => {
        const r = await api("relays/config", body);
        if (r.reboot) {
            toast(r.repair_hint
                ? "Saved. The controller restarts to update Apple Home and Alexa: remove and re-add it there if they don't update."
                : "Saved. The controller restarts to pass the new names to Apple Home. Names you set in the Home app stay.");
            waitForRestart();
            return;
        }
        await loadRelays();
        toast(r.repair_hint
            ? "Saved. The devices shown in Apple Home and Alexa changed: remove and re-add the controller there if they don't update."
            : "Saved.");
    });
});

// ---------- wifi tab ----------
// A network name can start or end with a space, which a person can't see but joining
// needs. Show those spaces as ␣ and say so.
const showSpaces = s => (s || "").replace(/^ +| +$/g, m => "␣".repeat(m.length));
function edgeSpaces(s) {
    const start = /^ /.test(s || ""), end = / $/.test(s || "");
    return start && end ? "starts and ends with a space" : start ? "starts with a space" : end ? "ends with a space" : "";
}
function noteSsidSpaces() {
    const v = $("#wifi-form").ssid.value, note = edgeSpaces(v);
    $("#ssid-spaces").textContent = note ? `“${showSpaces(v)}” ${note}, shown as ␣.` : "";
}
$("#wifi-form").ssid.addEventListener("input", noteSsidSpaces);

async function loadWifi() {
    const w = await api("wifi");
    facts($("#wifi-facts"), [
        ["Network", w.ssid ? showSpaces(w.ssid) : "—"],
        ["Status", w.connected ? "Connected" : w.error ? `Not connected: ${w.error}` : "Not connected"],
        ["IP address", w.ip],
        ["Signal", signal(w.rssi)],
    ]);
    const wf = $("#wifi-form");
    if (!wf.ssid.value) wf.ssid.value = w.ssid || "";
    noteSsidSpaces();
    const df = $("#device-form");
    df.name.value = w.name;
    df.hostname.value = w.hostname;
    $("#host-preview").textContent = w.hostname;
}

$("#device-form").hostname.addEventListener("input", e => ($("#host-preview").textContent = e.target.value));

$("#wifi-scan").addEventListener("click", e =>
    busy(e.target, async () => {
        e.target.textContent = "Scanning…";
        try {
            const { networks } = await api("wifi/scan");
            const form = $("#wifi-form");
            $("#wifi-networks").replaceChildren(...(networks.length ? networks.map(n =>
                el("li", {},
                    el("button", { type: "button", class: "link", onclick: () => { form.ssid.value = n.ssid; noteSsidSpaces(); form.wifi_key.focus(); } }, showSpaces(n.ssid)),
                    el("span", { class: "meta" }, [edgeSpaces(n.ssid), n.secure ? "secured" : "open", `${n.rssi} dBm`].filter(Boolean).join(" · ")))) :
                [el("li", { class: "muted" }, "No networks found.")]));
        } finally {
            e.target.textContent = "Scan for networks";
        }
    }));

$("#wifi-form").addEventListener("submit", e => {
    e.preventDefault();
    const f = e.target;
    const spaces = edgeSpaces(f.ssid.value);
    if (!confirm(`Switch the controller to “${showSpaces(f.ssid.value)}”${spaces ? ` (the name ${spaces})` : ""}? This page will lose its connection while it reconnects.`)) return;
    busy(f, async () => {
        const body = { ssid: f.ssid.value }; // untrimmed: a name can end in a space
        if (f.wifi_key.value) body.password = f.wifi_key.value;
        await api("wifi", body);
        f.wifi_key.value = "";
        toast("Saved. Reconnecting…");
    });
});

$("#device-form").addEventListener("submit", e => {
    e.preventDefault();
    const f = e.target;
    busy(f, async () => {
        await api("device", { name: f.name.value.trim(), hostname: f.hostname.value.trim() });
        await loadWifi();
        toast("Saved.");
    });
});

// ---------- pairing tabs ----------
async function loadPairing() {
    const p = await api("pairing");
    const hk = p.homekit, mt = p.matter;

    const hs = $("#hk-status");
    $("#hk-qr").hidden = !hk;
    $("#hk-reset").disabled = !hk;
    if (hk) {
        $("#hk-qr").replaceChildren(qrSvg(hk.qr));
        $("#hk-code").textContent = hk.setup_code;
        hs.textContent = hk.paired ? `Paired (${hk.controllers} controller${hk.controllers === 1 ? "" : "s"})` : "Not paired: ready to add";
        hs.className = "pill " + (hk.paired ? "ok" : "move");
    } else {
        $("#hk-code").textContent = "";
        // HomeKit only starts with something to show: say so when that's the reason.
        const st = await api("status").catch(() => null);
        const nothing = st && st.relays.every(r => r.role === "unused");
        hs.textContent = nothing
            ? "Off: every relay is Unused, so there's nothing to add. Give relays a job on the Relays tab."
            : "HomeKit is off on this controller";
        hs.className = "pill";
    }

    const f = $("#matter-form");
    $("#mt-qr").hidden = !mt;
    if (!mt) {
        $("#mt-code").textContent = "";
        $("#mt-status").textContent = "Matter is off on this controller";
        $("#mt-status").className = "pill";
        $("#mt-window").disabled = true;
        $("#mt-fabrics").replaceChildren();
        $$("input, select, button", f).forEach(x => (x.disabled = true));
        return;
    }
    $$("input, select, button", f).forEach(x => (x.disabled = false));
    $("#mt-qr").replaceChildren(qrSvg(mt.qr));
    $("#mt-code").textContent = mt.manual_code.replace(/^(\d{4})(\d{3})(\d{4})$/, "$1-$2-$3");
    const ms = $("#mt-status");
    ms.textContent = mt.window_open
        ? (mt.commissioned ? "Pairing window open" : "Not paired: ready to add")
        : mt.commissioned ? `Paired with ${mt.fabrics.length} app${mt.fabrics.length === 1 ? "" : "s"}` : "Not paired";
    ms.className = "pill " + (mt.window_open ? "move" : mt.commissioned ? "ok" : "");
    $("#mt-window").disabled = !mt.commissioned || mt.window_open;

    $("#mt-fabrics").replaceChildren(...(mt.fabrics.length ? mt.fabrics.map(fb =>
        el("li", {},
            el("span", { class: "label" }, fb.label || vendorName(fb.vendor_id),
                el("span", { class: "meta" }, ` · fabric ${fb.index}`)),
            el("button", { type: "button", class: "small danger", onclick: ev => removeFabric(ev.target, fb) }, "Remove"))) :
        [el("li", { class: "muted" }, "None yet.")]));

    f.allow_open.checked = mt.allow_open;
    f.type.value = mt.type;
}

const VENDORS = { 0x1217: "Amazon Alexa", 0x6006: "Google Home", 0x110a: "SmartThings", 0x1349: "Apple Home" };
const vendorName = id => VENDORS[id] ?? `Vendor 0x${id.toString(16).toUpperCase().padStart(4, "0")}`;

function removeFabric(btn, fb) {
    if (!confirm(`Remove ${fb.label || vendorName(fb.vendor_id)}? It will no longer control this door.`)) return;
    busy(btn, async () => {
        const r = await api("matter/remove", { fabric_index: fb.index });
        if (r.reboot) {
            toast("Removed. No Matter apps are left, so the controller restarts, ready to be added again.");
            return waitForRestart();
        }
        await loadPairing();
        toast("Removed.");
    });
}

$("#hk-reset").addEventListener("click", e => {
    if (!confirm("Remove this controller from Apple Home? Siri, automations and the Home app tile stop working until it is added again.")) return;
    busy(e.target, async () => {
        const r = await api("homekit/reset", {});
        toast("HomeKit pairing reset. Remove the accessory in the Home app too, then add it again.");
        if (r.reboot) return waitForRestart();
        await loadPairing();
    });
});

$("#mt-window").addEventListener("click", e =>
    busy(e.target, async () => {
        await api("matter/window", {});
        await loadPairing();
        toast("Pairing window open for 15 minutes.");
    }));

$("#matter-form").addEventListener("submit", e => {
    e.preventDefault();
    const f = e.target;
    busy(f, async () => {
        const r = await api("matter", { allow_open: f.allow_open.checked, type: f.type.value });
        toast(r.restart_required ? "Saved. Restart the controller for the new device type to take effect." : "Saved.");
    });
});

// ---------- firmware tab ----------
async function loadFirmware() {
    const fw = await api("firmware");
    facts($("#fw-facts"), [
        ["Version", fw.version],
        ["Built", fw.build_date],
        ["ESP-IDF", fw.idf],
        ["Running from", fw.partition],
    ]);
    $("#fw-form").dataset.max = fw.max_size;
}

$("#fw-check").addEventListener("click", e =>
    busy(e.target, async () => {
        const out = $("#fw-check-result");
        const btn = $("#fw-update");
        btn.hidden = true;
        const r = await api("update/check");
        if (!r.configured) {
            out.textContent = "Online updates aren't available yet. Install from a file instead.";
            return;
        }
        if (!r.available) {
            out.textContent = `Up to date (${r.current}).`;
            return;
        }
        out.textContent = `Version ${r.latest} is available (installed: ${r.current}). `;
        if (r.notes_url) {
            const a = document.createElement("a");
            a.href = r.notes_url;
            a.target = "_blank";
            a.rel = "noopener noreferrer";
            a.textContent = "What's new";
            out.append(a);
        }
        btn.textContent = `Install ${r.latest}`;
        btn.dataset.version = r.latest;
        btn.hidden = false;
    }));

$("#fw-update").addEventListener("click", e => {
    const v = e.target.dataset.version;
    if (!confirm(`Install version ${v}? The controller downloads it and checks it's a signed RelayControl release; the door keeps working meanwhile. Then it restarts, and the door can't be used for about a minute.`)) return;
    const out = $("#fw-check-result");
    const prog = $("#fw-update-progress");
    busy(e.target, async () => {
        await api("update/install", { version: v });
        e.target.hidden = true;
        out.textContent = `Downloading ${v}…`;
        prog.value = 0;
        prog.hidden = false;
        try {
            for (let misses = 0; ;) {
                await new Promise(res => setTimeout(res, 1000));
                let st;
                try {
                    st = await api("update/status");
                    misses = 0;
                } catch (err) {
                    if (err.status === 401) throw err;
                    if (++misses < 10) continue; // a dropped poll: try again
                    out.textContent = "";
                    return waitForRestart(); // gone quiet: most likely restarting
                }
                if (st.total) prog.value = (st.received / st.total) * 100;
                if (st.state === "installed") {
                    out.textContent = "";
                    toast(`Installed ${st.version}. Restarting…`);
                    return waitForRestart();
                }
                if (st.state !== "installing") {
                    out.textContent = "";
                    throw new ApiError(st.status || 502, { error: st.error || "The install stopped. Check again." });
                }
            }
        } finally {
            prog.hidden = true;
        }
    });
});

$("#fw-form").addEventListener("submit", e => {
    e.preventDefault();
    const f = e.target;
    const file = f.image.files[0];
    if (!file) return;
    if (Number(f.dataset.max) && file.size > Number(f.dataset.max)) return formError(f, "That file is too big for this controller.");
    if (!confirm(`Install ${file.name}? The controller restarts afterwards.`)) return;
    const prog = $("#fw-progress");
    prog.hidden = false;
    prog.value = 0;
    busy(f, async () => {
        try {
            const r = await api("firmware", undefined, { raw: file, onProgress: p => (prog.value = p * 100) });
            toast(`Installed ${r.version}. Restarting…`);
            f.reset();
            waitForRestart();
        } finally {
            prog.hidden = true;
        }
    });
});

$("#btn-reboot").addEventListener("click", e => {
    if (!confirm("Restart the controller now?")) return;
    busy(e.target, async () => {
        await api("reboot", {});
        toast("Restarting…");
        waitForRestart();
    });
});

$("#reset-form").addEventListener("submit", e => {
    e.preventDefault();
    const f = e.target;
    if (f.confirm.value.trim().toLowerCase() !== "factory reset") return formError(f, "Type “factory reset” to confirm.");
    busy(f, async () => {
        await api("factory-reset", { confirm: "factory reset" });
        csrf = null;
        toast("Factory reset. The controller is restarting into setup mode.");
        waitForRestart();
    });
});

// After a restart: wait for the device to drop off and come back, then start again.
function waitForRestart() {
    stopPolling();
    $("#dev-meta").textContent = "Restarting…";
    setTimeout(start, 4000);
}

// ---------- security tab ----------
$("#password-form").addEventListener("submit", e => {
    e.preventDefault();
    const f = e.target;
    if (f.new.value !== f.confirm.value) return formError(f, "The new passwords don't match.");
    busy(f, async () => {
        await api("password", { current: f.current.value, new: f.new.value });
        f.reset();
        toast("Password changed.");
    });
});

// Remote access keys: docs/API.md "Remotes".
async function loadRemotes() {
    const r = await api("remotes");
    $("#remote-list").replaceChildren(...(r.remotes.length ? r.remotes.map(k =>
        el("li", {},
            el("span", { class: "label" }, k.name, el("span", { class: "meta" }, ` · key ${k.id}`)),
            el("button", { type: "button", class: "small danger", onclick: ev => removeRemote(ev.target, k) }, "Remove"))) :
        [el("li", { class: "muted" }, "None yet.")]));
    const full = r.remotes.length >= r.max;
    $$("input, button", $("#remote-form")).forEach(x => (x.disabled = full));
    formError($("#remote-form"), full ? `There are already ${r.max} remotes. Remove one to add another.` : "");
}

function hideRemoteCode() {
    $("#remote-code").value = ""; // don't leave the secret in the page
    $("#remote-new").hidden = true;
}

function removeRemote(btn, k) {
    if (!confirm(`Remove “${k.name}”? It will no longer control this door.`)) return;
    busy(btn, async () => {
        await api("remotes/remove", { id: k.id });
        hideRemoteCode();
        toast("Removed.");
        await loadRemotes();
    });
}

$("#remote-form").addEventListener("submit", e => {
    e.preventDefault();
    const f = e.target;
    busy(f, async () => {
        const r = await api("remotes/add", { name: f.name.value.trim() });
        f.reset();
        $("#remote-new-title").textContent = `Access code for “${r.name}”`;
        $("#remote-code").value = r.code;
        $("#remote-new").hidden = false;
        await loadRemotes();
    });
});

$("#remote-copy").addEventListener("click", async () => {
    const c = $("#remote-code");
    c.select();
    // The page is plain HTTP, where navigator.clipboard doesn't exist: fall back to the old way.
    let ok = false;
    try {
        if (navigator.clipboard) {
            await navigator.clipboard.writeText(c.value);
            ok = true;
        } else {
            ok = document.execCommand("copy");
        }
    } catch { /* told below */ }
    toast(ok ? "Copied." : "Couldn't copy. The code is selected: copy it by hand.", !ok);
});
$("#remote-done").addEventListener("click", hideRemoteCode);

start();
