// Login throttling rules (docs/API.md "Authentication"): counted per client address.
import { test } from "node:test";
import assert from "node:assert/strict";

import { Sessions } from "../src/auth.js";

test("a locked-out client doesn't lock out another", () => {
    let t = 0;
    const s = new Sessions(() => t);
    for (let i = 0; i < 5; i++) s.loginFailed("10.0.0.9");
    assert.equal(s.retryAfter("10.0.0.9"), 30);
    assert.equal(s.retryAfter("10.0.0.2"), 0);

    s.loginFailed("10.0.0.9"); // the wait doubles
    assert.equal(s.retryAfter("10.0.0.9"), 60);
    t += 61 * 1000;
    assert.equal(s.retryAfter("10.0.0.9"), 0);

    s.loginSucceeded("10.0.0.9");
    for (let i = 0; i < 4; i++) s.loginFailed("10.0.0.9");
    assert.equal(s.retryAfter("10.0.0.9"), 0); // a success reset the count
});

test("the client table is bounded", () => {
    let t = 0;
    const s = new Sessions(() => t);
    for (let i = 0; i < 20; i++) {
        t++;
        s.loginFailed(`10.0.0.${i}`);
    }
    assert.ok(s.clients.size <= 8);
});
