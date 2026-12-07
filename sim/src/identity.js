// Per-instance identity, generated once and kept in sim/.state/<id>/identity.json so the
// simulated controller keeps its pairings across restarts. Mirrors what the firmware will
// store in its factory NVS partition: unique name, MAC-like ID, HomeKit and Matter codes.
import { randomBytes, randomInt } from "node:crypto";
import { mkdirSync, readFileSync, writeFileSync, existsSync } from "node:fs";
import { join } from "node:path";

const INVALID_MATTER_PASSCODES = new Set([
    0, 11111111, 22222222, 33333333, 44444444, 55555555, 66666666, 77777777, 88888888, 99999999,
    12345678, 87654321,
]);
const INVALID_HAP_CODES = new Set([
    "00000000", "11111111", "22222222", "33333333", "44444444", "55555555", "66666666",
    "77777777", "88888888", "99999999", "12345678", "87654321",
]);

function hapPincode() {
    let digits;
    do {
        digits = String(randomInt(0, 100000000)).padStart(8, "0");
    } while (INVALID_HAP_CODES.has(digits));
    return `${digits.slice(0, 3)}-${digits.slice(3, 5)}-${digits.slice(5)}`;
}

function matterPasscode() {
    let p;
    do {
        p = randomInt(1, 99999999);
    } while (INVALID_MATTER_PASSCODES.has(p));
    return p;
}

function setupId() {
    const chars = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    return Array.from({ length: 4 }, () => chars[randomInt(0, chars.length)]).join("");
}

export function loadIdentity(stateRoot, instance, name) {
    const dir = join(stateRoot, String(instance));
    mkdirSync(dir, { recursive: true });
    const file = join(dir, "identity.json");
    let id;
    if (existsSync(file)) {
        id = JSON.parse(readFileSync(file, "utf8"));
    } else {
        const mac = randomBytes(6);
        mac[0] = (mac[0] | 0x02) & 0xfe; // locally administered, unicast
        id = {
            instance,
            suffix: mac.subarray(4).toString("hex").toUpperCase(),
            hapUsername: [...mac].map(b => b.toString(16).padStart(2, "0").toUpperCase()).join(":"),
            hapPincode: hapPincode(),
            hapSetupId: setupId(),
            matterPasscode: matterPasscode(),
            matterDiscriminator: randomInt(0, 4096),
        };
    }
    id.name = name || id.name || `Garage Door ${id.suffix}`;
    writeFileSync(file, JSON.stringify(id, null, 2));
    return { ...id, dir };
}
