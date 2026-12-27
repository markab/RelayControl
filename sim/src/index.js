#!/usr/bin/env node
// RelayControl simulator: a stand-in for the board on the local network.
// See sim/README.md. Usage: npm start -- [--instance N] [--name "Garage Left"] [--matter-type window|closure]
import { execFileSync } from "node:child_process";
import { networkInterfaces } from "node:os";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { parseArgs } from "node:util";
import readline from "node:readline";
import qrcode from "qrcode-terminal";

import { Settings, travelTimes } from "./config.js";
import { SimDoor } from "./door.js";
import { loadIdentity } from "./identity.js";
import { SimRelays } from "./relays.js";
import { startWeb } from "./web.js";

const VERSION = "0.0.1-sim";
const here = dirname(fileURLToPath(import.meta.url));

const { values: args } = parseArgs({
    options: {
        instance: { type: "string", default: "1" },
        name: { type: "string" },
        "matter-type": { type: "string" },
        "close-only": { type: "boolean" },
        "no-homekit": { type: "boolean", default: false },
        "no-matter": { type: "boolean", default: false },
        travel: { type: "string" },
        interface: { type: "string", default: "auto" },
        "update-manifest": { type: "string" },
        help: { type: "boolean", short: "h", default: false },
    },
});

if (args.help) {
    console.log(`RelayControl simulator

  --instance N         run several side by side (1, 2, ...); each keeps its own identity and pairings
  --name "Garage Left" name shown in Apple Home / Alexa (saved per instance)
  --matter-type T      window (Window Covering) or closure (Matter 1.5 garage door); saved
  --close-only         refuse OPEN from Matter/Alexa (firmware's "allow open" option off); saved
  --no-homekit         Matter only
  --no-matter          HomeKit only
  --travel SECONDS     door travel time, each way (default 12 on first run); saved
  --interface IF       network interface to advertise on (default: the one with the default route; "all" for every one)
  --update-manifest M  release manifest for "Check for update": a URL, or a file such as
                       ../dist/esp32s3-relay-6ch/manifest.json from tools/package_release.sh

Settings changed on the configuration page are kept in .state/N/settings.json.
Keys while running: o open, c close, s stop, i identify, q quit`);
    process.exit(0);
}

const instance = Number.parseInt(args.instance, 10);
if (!Number.isInteger(instance) || instance < 1 || instance > 50) {
    console.error("--instance must be 1-50");
    process.exit(1);
}
if (args["matter-type"] !== undefined && !["window", "closure"].includes(args["matter-type"])) {
    console.error("--matter-type must be window or closure");
    process.exit(1);
}

const identity = loadIdentity(process.env.RC_SIM_STATE ?? join(here, "..", ".state"), instance, args.name);
const ports = { hap: 51820 + instance, matter: 5540 + instance, web: 8080 + instance };
const tag = `[${identity.name}]`;
const log = msg => console.log(`${new Date().toLocaleTimeString()} ${tag} ${msg}`);

// Saved settings (the firmware's NVS); command-line options override and are saved.
const settings = new Settings(identity.dir, identity, { travelS: 12 });
if (args.travel !== undefined) {
    const t = Number(args.travel);
    if (!Number.isInteger(t) || t < 3 || t > 120) {
        console.error("--travel must be 3-120 seconds");
        process.exit(1);
    }
    Object.assign(settings.data.relays.door, travelTimes(t, t));
}
if (args["matter-type"] !== undefined) settings.data.matter.type = args["matter-type"];
if (args["close-only"] !== undefined) settings.data.matter.allow_open = !args["close-only"];
settings.save();

const relays = new SimRelays({ log });
relays.setConfig(settings.data.relays);
const doorCfg = settings.data.relays.door;
const door = new SimDoor({
    openTravelMs: doorCfg.open_travel_s * 1000,
    closeTravelMs: doorCfg.close_travel_s * 1000,
    pulseMs: doorCfg.pulse_ms,
    stopMode: doorCfg.stop_mode,
    log,
    onPulse: (input, ms, why) => {
        const ch = settings.data.relays.channels.find(c => c.role === `door_${input}`)?.ch;
        if (!ch) return log(`  [relay] no relay assigned to door ${input.toUpperCase()}: nothing pulsed`);
        try {
            relays.pulse(ch, ms, `door ${input.toUpperCase()} input: ${why}`);
        } catch (e) {
            log(`  [relay] ${e.message}`);
        }
    },
});
door.on("change", s => log(`door: ${s.state}${s.state === "stopped" ? ` at ${s.position}%` : ""} (target ${s.target})`));

// Advertise on one interface only. A Mac with VPNs, AirDrop and both Ethernet and Wi-Fi up otherwise
// advertises dozens of unreachable addresses, and Apple Home / Alexa stall trying them in turn.
function defaultInterface() {
    try {
        const out = process.platform === "darwin"
            ? execFileSync("route", ["-n", "get", "default"], { encoding: "utf8" }).match(/interface:\s*(\S+)/)
            : execFileSync("ip", ["route", "show", "default"], { encoding: "utf8" }).match(/\bdev\s+(\S+)/);
        return out?.[1];
    } catch {
        return undefined;
    }
}
const netIf = args.interface === "all" ? undefined : args.interface === "auto" ? defaultInterface() : args.interface;
if (netIf && !networkInterfaces()[netIf]) {
    console.error(`--interface ${netIf}: no such interface (have: ${Object.keys(networkInterfaces()).join(", ")})`);
    process.exit(1);
}

function identify(source) {
    log(`*** IDENTIFY from ${source}: LED blinking blue, buzzer beeping ***`);
}

function lanAddresses() {
    const ifs = networkInterfaces();
    return (netIf ? [ifs[netIf]] : Object.values(ifs))
        .flat()
        .filter(a => a && a.family === "IPv4" && !a.internal)
        .map(a => a.address);
}

async function main() {
    console.log(`\nRelayControl simulator — "${identity.name}" (instance ${instance}, id ${identity.suffix})`);
    console.log(`Network interface: ${netIf ?? "all"}\n`);
    const stoppers = [];
    let hk = null, mt = null;

    if (!args["no-homekit"]) {
        const { startHomeKit } = await import("./homekit.js");
        hk = await startHomeKit({ door, identity, port: ports.hap, netIf, version: VERSION, onIdentify: identify, log });
        stoppers.push(hk.stop);
        console.log("\nApple Home: Add Accessory → scan this code (or type the setup code):");
        qrcode.generate(hk.setupURI, { small: true });
        console.log(`  HomeKit setup code: ${hk.pincode}${hk.paired() ? "   (already paired)" : ""}\n`);
    }

    if (!args["no-matter"]) {
        const { startMatter } = await import("./matter.js");
        mt = await startMatter({
            door, identity, port: ports.matter, netIf, type: settings.data.matter.type,
            allowOpen: settings.data.matter.allow_open, version: VERSION, onIdentify: identify, log,
        });
        stoppers.push(mt.stop);
        console.log("\nAlexa app: Devices → + → Add Device → Matter → scan this code:");
        qrcode.generate(mt.qrPairingCode, { small: true });
        console.log(`  Matter manual code: ${mt.manualPairingCode}${mt.commissioned() ? "   (already paired)" : ""}\n`);
    }

    const web = startWeb({
        port: ports.web, webRoot: join(here, "..", "..", "web"), settings, door, relays,
        homekit: hk, matter: mt, identify, version: VERSION, lanAddresses, log,
        updateManifest: args["update-manifest"] && !/^https?:\/\//.test(args["update-manifest"]) ? resolve(args["update-manifest"]) : args["update-manifest"],
    });
    stoppers.push(web.close);
    console.log(`Configuration page: ${["localhost", ...lanAddresses()].map(a => `http://${a}:${ports.web}`).join("  ")}`);
    console.log("Keys: o open · c close · s stop · i identify · q quit\n");

    const quit = async () => {
        log("shutting down");
        for (const stop of stoppers) {
            try { await stop(); } catch { /* ignore */ }
        }
        door.close();
        process.exit(0);
    };
    process.on("SIGINT", quit);
    process.on("SIGTERM", quit);

    if (process.stdin.isTTY) {
        readline.emitKeypressEvents(process.stdin);
        process.stdin.setRawMode(true);
        process.stdin.on("keypress", (str, key) => {
            if (key?.ctrl && key.name === "c") return quit();
            switch (str) {
                case "o": door.command("open", "keyboard"); break;
                case "c": door.command("close", "keyboard"); break;
                case "s": door.command("stop", "keyboard"); break;
                case "i": identify("keyboard"); break;
                case "q": quit(); break;
            }
        });
    }
}

main().catch(e => {
    console.error(e);
    process.exit(1);
});
