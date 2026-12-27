// Simulated garage door: a JavaScript mirror of components/door_logic (timed travel, no sensors)
// plus a simulated opener so the door "moves" and reports a position.
import { EventEmitter } from "node:events";

export const DoorState = Object.freeze({
    CLOSED: "closed",
    OPENING: "opening",
    OPEN: "open",
    CLOSING: "closing",
    STOPPED: "stopped",
});

export class SimDoor extends EventEmitter {
    // onPulse(input, ms, why) drives the relay; stopMode: "same" (press the moving direction again to stop)
    // or "opposite" (press the other direction), as door_logic's DOOR_STOP_SAME_INPUT / OPPOSITE_INPUT.
    constructor({ openTravelMs = 12000, closeTravelMs = 12000, pulseMs = 500, reverseDelayMs = 1000, stopMode = "same", onPulse, log = console.log } = {}) {
        super();
        this.openTravelMs = openTravelMs;
        this.closeTravelMs = closeTravelMs;
        this.pulseMs = pulseMs;
        this.reverseDelayMs = reverseDelayMs;
        this.stopMode = stopMode;
        this.onPulse = onPulse;
        this.log = log;
        this.state = DoorState.CLOSED;
        this.target = DoorState.CLOSED;
        this.position = 0; // percent open, 0..100
        this.obstruction = false;
        this._timer = setInterval(() => this._tick(), 100);
        this._timer.unref?.();
        this._pending = null;
        this._lastTick = Date.now();
    }

    // Full travel time in the direction the door is moving.
    get travelMs() {
        return this.state === DoorState.OPENING ? this.openTravelMs : this.closeTravelMs;
    }

    close() {
        clearInterval(this._timer);
    }

    _pulse(input, why) {
        if (this.onPulse) this.onPulse(input, this.pulseMs, why);
        else this.log(`  [relay] ${input.toUpperCase()} input pulsed ${this.pulseMs} ms  — ${why}`);
    }

    // The input that stops the door while it moves in `state`.
    _stopInput(state) {
        const moving = state === DoorState.OPENING ? "open" : "close";
        return this.stopMode === "same" ? moving : moving === "open" ? "close" : "open";
    }

    _set(state) {
        if (state !== this.state) {
            this.state = state;
        }
        this.emit("change", this.snapshot());
    }

    snapshot() {
        return { state: this.state, target: this.target, position: Math.round(this.position), obstruction: this.obstruction };
    }

    command(cmd, source = "?") {
        this.log(`  [${source}] command: ${cmd}`);
        if (cmd === "stop") {
            this._pending = null;
            if (this.state === DoorState.OPENING || this.state === DoorState.CLOSING) {
                this._pulse(this._stopInput(this.state), "stop");
                this._set(DoorState.STOPPED);
            }
            return;
        }
        const wantEnd = cmd === "open" ? DoorState.OPEN : DoorState.CLOSED;
        const wantMove = cmd === "open" ? DoorState.OPENING : DoorState.CLOSING;
        const against = cmd === "open" ? DoorState.CLOSING : DoorState.OPENING;

        if (this.state === wantEnd || this.state === wantMove) {
            this._pending = null;
            this.target = wantEnd;
            this.emit("change", this.snapshot());
            return;
        }
        if (this.state === against) {
            this._pulse(this._stopInput(this.state), "stop before reversing");
            this.target = wantEnd;
            this._pending = { input: cmd, at: Date.now() + this.reverseDelayMs };
            this._set(DoorState.STOPPED);
            return;
        }
        this._pending = null;
        this._start(cmd);
    }

    _start(input) {
        this._pulse(input, input === "open" ? "open" : "close");
        this.target = input === "open" ? DoorState.OPEN : DoorState.CLOSED;
        this.obstruction = false;
        this._set(input === "open" ? DoorState.OPENING : DoorState.CLOSING);
    }

    _tick() {
        const now = Date.now();
        const dt = now - this._lastTick;
        this._lastTick = now;

        if (this._pending && now >= this._pending.at) {
            const p = this._pending;
            this._pending = null;
            this._start(p.input);
            return;
        }
        if (this.state !== DoorState.OPENING && this.state !== DoorState.CLOSING) {
            return;
        }
        const step = (dt / this.travelMs) * 100;
        if (this.state === DoorState.OPENING) {
            this.position = Math.min(100, this.position + step);
            if (this.position >= 100) {
                this._set(DoorState.OPEN);
                return;
            }
        } else {
            this.position = Math.max(0, this.position - step);
            if (this.position <= 0) {
                this._set(DoorState.CLOSED);
                return;
            }
        }
        this.emit("progress", this.snapshot());
    }
}
