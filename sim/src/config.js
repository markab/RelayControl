// Persistent settings for one simulated controller: .state/<N>/settings.json.
// The firmware keeps the same things in NVS. Validation follows docs/API.md.
import { readFileSync, writeFileSync, existsSync, rmSync } from "node:fs";
import { join } from "node:path";

export const CHANNELS = 6;
export const ROLES = ["door_open", "door_close", "momentary", "switch", "light", "unused"];
// GPIOs offered for reed switches: on the board's headers and used for nothing else there
// (Waveshare's schematic; components/settings/include/settings.h).
export const SENSOR_GPIO_OPTIONS = [4, 5, 6, 7, 15, 16];
export const DEBOUNCE_DEFAULT_MS = 50;
const SENSOR_DOOR_DEFAULTS = { closed_sensor_active: "present", open_sensor_active: "present",
    closed_sensor_travel: "stops", open_sensor_travel: "stops", sensor_debounce_ms: DEBOUNCE_DEFAULT_MS };

export class ValidationError extends Error {}

// travel_s is the longer, for firmware and clients from before 0.1.7, which know only that.
export const travelTimes = (open, close) => ({ travel_s: Math.max(open, close), open_travel_s: open, close_travel_s: close });

export function defaultRelays(travelS = 20) {
    return {
        channels: Array.from({ length: CHANNELS }, (_, i) => ({
            ch: i + 1,
            role: i === 0 ? "door_open" : i === 1 ? "door_close" : "unused",
            name: "",
            pulse_ms: 500,
        })),
        door: { pulse_ms: 500, ...travelTimes(travelS, travelS), stop_mode: "same", closed_sensor_gpio: null, open_sensor_gpio: null, ...SENSOR_DOOR_DEFAULTS },
    };
}

const int = (v, lo, hi, what) => {
    if (!Number.isInteger(v) || v < lo || v > hi) throw new ValidationError(`${what} must be a whole number from ${lo} to ${hi}`);
    return v;
};

export function validateRelays(body) {
    if (!body || !Array.isArray(body.channels) || body.channels.length !== CHANNELS || typeof body.door !== "object") {
        throw new ValidationError(`Expected ${CHANNELS} channels and a door section`);
    }
    const channels = body.channels.map((c, i) => {
        const ch = i + 1;
        if (c?.ch !== ch) throw new ValidationError(`Channels must be listed 1 to ${CHANNELS} in order`);
        if (!ROLES.includes(c.role)) throw new ValidationError(`Relay ${ch}: unknown role`);
        const name = typeof c.name === "string" ? c.name.trim() : "";
        if (name.length > 32) throw new ValidationError(`Relay ${ch}: name is longer than 32 characters`);
        if (["momentary", "switch", "light"].includes(c.role) && !name) {
            throw new ValidationError(`Relay ${ch}: give it a name, shown in Apple Home and Alexa`);
        }
        const pulse_ms = c.role === "momentary" ? int(c.pulse_ms, 100, 10000, `Relay ${ch} pulse`) : 500;
        return { ch, role: c.role, name: c.role === "unused" || c.role.startsWith("door_") ? "" : name, pulse_ms };
    });
    const opens = channels.filter(c => c.role === "door_open").length;
    const closes = channels.filter(c => c.role === "door_close").length;
    if (opens > 1 || closes > 1) throw new ValidationError("Only one relay can be the door's open relay, and one its close relay");
    if (opens !== closes) throw new ValidationError("The garage door needs both an open relay and a close relay");

    const d = body.door;
    const gpio = (v, what) => {
        if (v === null || v === undefined) return null;
        if (!SENSOR_GPIO_OPTIONS.includes(v)) throw new ValidationError(`${what}: GPIO ${v} isn't available`);
        return v;
    };
    // Missing (a page or settings from before 0.1.4): present, as the firmware.
    const magnet = (v, what) => {
        if (v === undefined) return "present";
        if (v !== "present" && v !== "absent") throw new ValidationError(`${what}: active when the magnet is present or absent`);
        return v;
    };
    // Missing (from before 0.1.6): stops, as the firmware.
    const travel = (v, what) => {
        if (v === undefined) return "stops";
        if (v !== "stops" && v !== "passes") throw new ValidationError(`${what}: the door stops at the switch or passes it`);
        return v;
    };
    const door = {
        pulse_ms: int(d.pulse_ms, 100, 2000, "Door pulse length"),
        // Missing (from before 0.1.7): the single travel_s, as the firmware.
        ...travelTimes(int(d.open_travel_s === undefined ? d.travel_s : d.open_travel_s, 3, 120, "Time to open"),
            int(d.close_travel_s === undefined ? d.travel_s : d.close_travel_s, 3, 120, "Time to close")),
        stop_mode: ["same", "opposite"].includes(d.stop_mode) ? d.stop_mode : (() => { throw new ValidationError("Unknown stop mode"); })(),
        closed_sensor_gpio: gpio(d.closed_sensor_gpio, "Closed sensor"),
        open_sensor_gpio: gpio(d.open_sensor_gpio, "Open sensor"),
        closed_sensor_active: magnet(d.closed_sensor_active, "Closed sensor"),
        open_sensor_active: magnet(d.open_sensor_active, "Open sensor"),
        closed_sensor_travel: travel(d.closed_sensor_travel, "Closed sensor"),
        open_sensor_travel: travel(d.open_sensor_travel, "Open sensor"),
        sensor_debounce_ms: d.sensor_debounce_ms === undefined ? DEBOUNCE_DEFAULT_MS : int(d.sensor_debounce_ms, 10, 500, "Sensor debounce"),
    };
    if (door.closed_sensor_gpio !== null && door.closed_sensor_gpio === door.open_sensor_gpio) {
        throw new ValidationError("The two sensors need different GPIOs");
    }
    return { channels, door };
}

// The devices Apple Home / Alexa would see; if this changes, they may need re-pairing.
export function exposedSignature(relays) {
    return relays.channels.filter(c => c.role !== "unused" && c.role !== "door_close")
        .map(c => (c.role === "door_open" ? "door" : `${c.ch}:${c.role}`)).join(",");
}

export function validHostname(h) {
    return typeof h === "string" && /^[a-z0-9]([a-z0-9-]{0,30}[a-z0-9])?$/.test(h);
}

export class Settings {
    constructor(dir, identity, { travelS }) {
        this.file = join(dir, "settings.json");
        this.identityFile = join(dir, "identity.json");
        this.identity = identity;
        this.travelS = travelS;
        this.data = existsSync(this.file) ? JSON.parse(readFileSync(this.file, "utf8")) : {};
        this.#fill();
    }

    #fill() {
        const d = this.data;
        d.admin ??= null;
        d.relays ??= defaultRelays(this.travelS);
        d.relays.door = { ...SENSOR_DOOR_DEFAULTS, ...d.relays.door }; // settings saved before 0.1.4
        const door = d.relays.door; // and before 0.1.7
        Object.assign(door, travelTimes(door.open_travel_s ?? door.travel_s, door.close_travel_s ?? door.travel_s));
        d.hostname ??= `relaycontrol-${this.identity.suffix.toLowerCase()}`;
        d.wifi ??= { ssid: "HomeNetwork", hasPassword: true };
        d.matter ??= { allow_open: true, type: "window" };
    }

    save() {
        writeFileSync(this.file, JSON.stringify(this.data, null, 2));
    }

    get name() {
        return this.identity.name;
    }

    set name(v) {
        this.identity.name = v;
        const id = JSON.parse(readFileSync(this.identityFile, "utf8"));
        id.name = v;
        writeFileSync(this.identityFile, JSON.stringify(id, null, 2));
    }

    // Factory reset: everything but the per-device identity (the firmware's fctry partition).
    reset() {
        rmSync(this.file, { force: true });
        this.data = {};
        this.#fill();
    }
}
