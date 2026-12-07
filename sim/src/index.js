#!/usr/bin/env node
// RelayControl simulator: a stand-in for the board on the local network.
// See sim/README.md. Usage: npm start -- [--instance N] [--name "Garage Left"] [--matter-type window|closure]
import { execFileSync } from "node:child_process";
import { createServer } from "node:http";
import { networkInterfaces } from "node:os";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";
import { parseArgs } from "node:util";
import readline from "node:readline";
import qrcode from "qrcode-terminal";

import { SimDoor } from "./door.js";
import { loadIdentity } from "./identity.js";

const VERSION = "0.0.1-sim";
const here = dirname(fileURLToPath(import.meta.url));

const { values: args } = parseArgs({
    options: {
        instance: { type: "string", default: "1" },
        name: { type: "string" },
        "matter-type": { type: "string", default: "window" },
        "close-only": { type: "boolean", default: false },
        "no-homekit": { type: "boolean", default: false },
        "no-matter": { type: "boolean", default: false },
        travel: { type: "string", default: "12" },
        interface: { type: "string", default: "auto" },
        help: { type: "boolean", short: "h", default: false },
    },
});

if (args.help) {
    console.log(`RelayControl simulator

  --instance N         run several side by side (1, 2, ...); each keeps its own identity and pairings
  --name "Garage Left" name shown in Apple Home / Alexa (saved per instance)
  --matter-type T      window (default, Window Covering) or closure (Matter 1.5 garage door)
  --close-only         refuse OPEN from Matter/Alexa (firmware's "allow open" option off)
  --no-homekit         Matter only
  --no-matter          HomeKit only
  --travel SECONDS     simulated door travel time (default 12)
  --interface IF       network interface to advertise on (default: the one with the default route; "all" for every one)

Keys while running: o open, c close, s stop, i identify, q quit`);
    process.exit(0);
}

const instance = Number.parseInt(args.instance, 10);
if (!Number.isInteger(instance) || instance < 1 || instance > 50) {
    console.error("--instance must be 1-50");
    process.exit(1);
}
if (!["window", "closure"].includes(args["matter-type"])) {
    console.error("--matter-type must be window or closure");
    process.exit(1);
}

const identity = loadIdentity(join(here, "..", ".state"), instance, args.name);
const ports = { hap: 51820 + instance, matter: 5540 + instance, web: 8080 + instance };
const tag = `[${identity.name}]`;
const log = msg => console.log(`${new Date().toLocaleTimeString()} ${tag} ${msg}`);

const door = new SimDoor({ travelMs: Number(args.travel) * 1000, log });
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

// --- minimal control page, a stand-in for the firmware's web UI "Control" tab ---
function startWeb() {
    const page = `<!doctype html><meta name=viewport content="width=device-width,initial-scale=1">
<title>${identity.name}</title>
<style>body{font:16px system-ui;margin:2em;max-width:28em}button{font-size:1.2em;margin:.3em;padding:.6em 1.2em}
#s{font-size:1.4em;margin:1em 0}</style>
<h1>${identity.name}</h1><p>Simulated RelayControl · ${VERSION} · relaycontrol-${identity.suffix}</p>
<div id=s>…</div>
<button onclick="cmd('open')">Open</button><button onclick="cmd('close')">Close</button><button onclick="cmd('stop')">Stop</button>
<button onclick="cmd('identify')">Identify</button>
<script>
async function cmd(c){await fetch('/api/'+c,{method:'POST'});poll()}
async function poll(){const s=await (await fetch('/api/status')).json();
document.getElementById('s').textContent=s.state+' · '+s.position+'% open · target '+s.target}
poll();setInterval(poll,700)</script>`;
    createServer((req, res) => {
        if (req.method === "GET" && req.url === "/") {
            res.writeHead(200, { "content-type": "text/html; charset=utf-8" });
            return res.end(page);
        }
        if (req.method === "GET" && req.url === "/api/status") {
            res.writeHead(200, { "content-type": "application/json" });
            return res.end(JSON.stringify(door.snapshot()));
        }
        const m = req.method === "POST" && req.url.match(/^\/api\/(open|close|stop|identify)$/);
        if (m) {
            if (m[1] === "identify") identify("web page");
            else door.command(m[1], "web");
            res.writeHead(204);
            return res.end();
        }
        res.writeHead(404);
        res.end();
    }).listen(ports.web);
}

async function main() {
    console.log(`\nRelayControl simulator — "${identity.name}" (instance ${instance}, id ${identity.suffix})`);
    console.log(`Network interface: ${netIf ?? "all"}\n`);
    const stoppers = [];

    if (!args["no-homekit"]) {
        const { startHomeKit } = await import("./homekit.js");
        const hk = await startHomeKit({ door, identity, port: ports.hap, netIf, version: VERSION, onIdentify: identify, log });
        stoppers.push(hk.stop);
        console.log("\nApple Home: Add Accessory → scan this code (or type the setup code):");
        qrcode.generate(hk.setupURI, { small: true });
        console.log(`  HomeKit setup code: ${hk.pincode}${hk.paired() ? "   (already paired)" : ""}\n`);
    }

    if (!args["no-matter"]) {
        const { startMatter } = await import("./matter.js");
        const mt = await startMatter({
            door, identity, port: ports.matter, netIf, type: args["matter-type"],
            allowOpen: !args["close-only"], version: VERSION, onIdentify: identify, log,
        });
        stoppers.push(mt.stop);
        console.log("\nAlexa app: Devices → + → Add Device → Matter → scan this code:");
        qrcode.generate(mt.qrPairingCode, { small: true });
        console.log(`  Matter manual code: ${mt.manualPairingCode}${mt.commissioned() ? "   (already paired)" : ""}\n`);
    }

    startWeb();
    console.log(`Control page: ${["localhost", ...lanAddresses()].map(a => `http://${a}:${ports.web}`).join("  ")}`);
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
