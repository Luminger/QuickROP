import assert from "node:assert/strict";
import {Buffer} from "node:buffer";
import {test} from "node:test";
import {createPayload, pinPayloadWithSuffix, retainBuffer, writeBase64Chunk} from "./stage";

function encodeBase64(bytes: Uint8Array): string {
    return Buffer.from(bytes).toString("base64");
}

function expectedChecksum(offset: number, chunk: Uint8Array): string {
    let sum = 0;
    let weighted = 0;

    for (let index = 0; index < chunk.length; index++) {
        const byte = chunk[index];

        sum += byte;
        weighted = (weighted + ((index & 255) + 1) * byte) % 65521;
    }
    return `${offset + chunk.length}:${sum}:${weighted}`;
}

test("createPayload validates length and allocates the buffer", () => {
    assert.throws(() => createPayload(0), /bad payload length/);
    assert.throws(() => createPayload(1.5), /bad payload length/);
    assert.throws(() => createPayload(16 * 1024 * 1024 + 1), /bad payload length/);
    assert.equal(createPayload(12), 12);
    assert.equal(globalThis.__PAYLOAD?.length, 12);
    globalThis.__PAYLOAD = undefined;
});

test("writeBase64Chunk decodes chunks and returns the checksum", () => {
    const payload = Uint8Array.from({length: 4096}, (_, index) => (index * 29 + 7) & 255);

    assert.equal(createPayload(payload.length), payload.length);
    for (let offset = 0; offset < payload.length; offset += 1024) {
        const chunk = payload.subarray(offset, offset + 1024);

        assert.equal(writeBase64Chunk(encodeBase64(chunk), offset, chunk.length),
                     expectedChecksum(offset, chunk));
    }
    assert.deepEqual(globalThis.__PAYLOAD, payload);
    globalThis.__PAYLOAD = undefined;
});

test("writeBase64Chunk accepts a full 32-KiB chunk and rejects bad bounds and encoding", () => {
    const chunk = Uint8Array.from({length: 32768}, (_, index) => (index * 17 + 3) & 255);
    const encoded = encodeBase64(chunk);

    assert.equal(createPayload(chunk.length), chunk.length);
    assert.equal(writeBase64Chunk(encoded, 0, chunk.length), expectedChecksum(0, chunk));
    assert.throws(() => writeBase64Chunk(encoded, 1, chunk.length), /invalid chunk bounds/);
    assert.throws(() => writeBase64Chunk(encoded, 0, chunk.length + 1), /invalid chunk bounds/);
    assert.throws(() => writeBase64Chunk(encoded.slice(1), 0, chunk.length), /invalid chunk bounds/);
    assert.throws(() => writeBase64Chunk("!!!!", 0, 3), /invalid base64 character/);
    assert.throws(() => writeBase64Chunk("AAA", 0, 2), /invalid chunk bounds/);
    assert.throws(() => writeBase64Chunk(encodeBase64(chunk.subarray(0, 3)), 0, 4),
                  /decoded size mismatch/);
    globalThis.__PAYLOAD = undefined;
});

test("retainBuffer exposes the payload buffer", () => {
    assert.equal(createPayload(5), 5);
    assert.equal(retainBuffer(), 5);
    assert.equal(globalThis.__ABUF, globalThis.__PAYLOAD?.buffer);
    globalThis.__PAYLOAD = undefined;
    globalThis.__ABUF = undefined;
    assert.throws(() => retainBuffer(), /payload missing/);
});

test("pinPayloadWithSuffix pads to 8 bytes, appends the suffix and clears payload", () => {
    for (const length of [1, 7, 8, 9, 2047, 2048, 2049, 5000]) {
        const payload = Uint8Array.from({length}, (_, index) => (index * 37 + 128) & 255);
        const suffix = "S".repeat(32);
        const padLength = (8 - (length & 7)) & 7;
        const expected = Buffer.from(payload).toString("latin1") + "A".repeat(padLength) + suffix;

        globalThis.__PAYLOAD = payload;
        globalThis.__ABUF = payload.buffer;
        globalThis.__TELSTR = suffix;
        assert.equal(pinPayloadWithSuffix(), expected.length, `length ${length}`);
        assert.equal(globalThis.__PSTR, expected, `length ${length}`);
        assert.equal(globalThis.__PAYLOAD, undefined);
        assert.equal(globalThis.__ABUF, undefined);
        globalThis.__PSTR = undefined;
    }
});

test("pinPayloadWithSuffix rejects missing payload or suffix", () => {
    globalThis.__PAYLOAD = new Uint8Array([1]);
    globalThis.__TELSTR = "";
    assert.throws(() => pinPayloadWithSuffix(), /payload or suffix missing/);
    globalThis.__PAYLOAD = undefined;
    globalThis.__TELSTR = "suffix";
    assert.throws(() => pinPayloadWithSuffix(), /payload or suffix missing/);
    globalThis.__TELSTR = undefined;
});
