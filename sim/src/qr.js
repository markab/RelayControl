// QR module matrix for the web API ({size, rows}), as the firmware will build with espressif/qrcode.
// Uses the QR encoder vendored in qrcode-terminal, which the simulator already depends on.
import { createRequire } from "node:module";

const require = createRequire(import.meta.url);
const QRCode = require("qrcode-terminal/vendor/QRCode");
const QRErrorCorrectLevel = require("qrcode-terminal/vendor/QRCode/QRErrorCorrectLevel");

export function qrMatrix(text) {
    const qr = new QRCode(-1, QRErrorCorrectLevel.M);
    qr.addData(text);
    qr.make();
    const size = qr.getModuleCount();
    const rows = [];
    for (let y = 0; y < size; y++) {
        let row = "";
        for (let x = 0; x < size; x++) row += qr.isDark(y, x) ? "1" : "0";
        rows.push(row);
    }
    return { size, rows };
}
