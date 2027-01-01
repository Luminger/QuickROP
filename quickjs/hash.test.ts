import assert from "node:assert/strict";
import {createHash} from "node:crypto";
import {test} from "node:test";
import {sha256} from "./hash";

function expectedSha256(payload: Uint8Array): string {
    return createHash("sha256").update(payload).digest("hex");
}

test("sha256 matches Node across padding boundaries", () => {
    const lengths = [1, 54, 55, 56, 57, 63, 64, 65, 127, 128, 129, 1023, 65537];

    for (const length of lengths) {
        const payload = Uint8Array.from({length}, (_, index) => (index * 73 + 19) & 255);

        globalThis.__PAYLOAD = payload;
        assert.equal(sha256(), expectedSha256(payload), `length ${length}`);
    }
    globalThis.__PAYLOAD = undefined;
});

test("sha256 rejects a missing payload", () => {
    globalThis.__PAYLOAD = undefined;
    assert.throws(() => sha256(), /payload missing/);
});
