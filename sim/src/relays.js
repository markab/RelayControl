// The six relays, with the same safety rules as components/relay_driver/relay_logic.c:
// door open/close relays are interlocked (never on together, dead time between them) and only pulse.
import { EventEmitter } from "node:events";

export class RelayError extends Error {}

const DEAD_TIME_MS = 300;
const DOOR_TEST_MAX_MS = 2000;
const UNUSED_PULSE_MS = 500;

export class SimRelays extends EventEmitter {
    constructor({ log, count = 6 }) {
        super();
        this.log = log;
        this.state = Array.from({ length: count }, (_, i) => ({ ch: i + 1, on: false, timer: null, lastOff: 0 }));
        this.cfg = null;
    }

    setConfig(relays) {
        this.allOff();
        this.cfg = relays;
    }

    channelCfg(ch) {
        return this.cfg.channels[ch - 1];
    }

    partnerOf(ch) {
        const role = this.channelCfg(ch).role;
        const want = role === "door_open" ? "door_close" : role === "door_close" ? "door_open" : null;
        return want ? this.cfg.channels.find(c => c.role === want)?.ch : undefined;
    }

    snapshot() {
        return this.state.map(s => {
            const c = this.channelCfg(s.ch);
            return { ch: s.ch, role: c.role, name: c.name, on: s.on };
        });
    }

    // Test command from the web page.
    command(ch, action, ms) {
        if (!Number.isInteger(ch) || ch < 1 || ch > this.state.length) throw new RelayError("No such relay");
        const role = this.channelCfg(ch).role;
        const isDoor = role === "door_open" || role === "door_close";
        if (action === "pulse") {
            const def = isDoor ? this.cfg.door.pulse_ms : role === "momentary" ? this.channelCfg(ch).pulse_ms : UNUSED_PULSE_MS;
            const len = ms ?? def;
            const max = isDoor ? DOOR_TEST_MAX_MS : 10000;
            if (!Number.isInteger(len) || len < 50 || len > max) throw new RelayError(`Pulse must be 50 to ${max} ms`);
            return this.pulse(ch, len, "test");
        }
        if (action === "on" || action === "off") {
            if (isDoor || role === "momentary") throw new RelayError("This relay only pulses");
            return action === "on" ? this.#on(ch, "test") : this.#off(ch);
        }
        throw new RelayError("Unknown action");
    }

    pulse(ch, ms, why) {
        this.#on(ch, why, ms);
        const s = this.state[ch - 1];
        s.timer = setTimeout(() => this.#off(ch), ms);
        s.timer.unref?.();
    }

    allOff() {
        for (const s of this.state) if (s.on) this.#off(s.ch);
    }

    #on(ch, why, pulseMs) {
        const s = this.state[ch - 1];
        if (s.on && pulseMs) throw new RelayError(`Relay ${ch} is already on`);
        const p = this.partnerOf(ch);
        if (p) {
            const ps = this.state[p - 1];
            if (ps.on) throw new RelayError(`Refused: relay ${p} is on (open and close are interlocked)`);
            if (Date.now() - ps.lastOff < DEAD_TIME_MS) throw new RelayError(`Refused: relay ${p} switched off under ${DEAD_TIME_MS} ms ago`);
        }
        if (s.on) return;
        s.on = true;
        this.log(`  [relay] CH${ch} ON${pulseMs ? ` for ${pulseMs} ms` : ""}  — ${why}`);
        this.emit("change");
    }

    #off(ch) {
        const s = this.state[ch - 1];
        clearTimeout(s.timer);
        s.timer = null;
        if (!s.on) return;
        s.on = false;
        s.lastOff = Date.now();
        this.emit("change");
    }
}
