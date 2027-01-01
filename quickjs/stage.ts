// Bounded debugger transport: decode 32-KiB chunks into one pinned buffer.
import type {} from "./types";

const BASE64_ALPHABET = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
const BASE64_DECODE = new Int16Array(256).fill(-1);
const MAX_PAYLOAD_BYTES = 16 * 1024 * 1024;
const MAX_CHUNK_BYTES = 32768;
const MAX_ENCODED_CHARS = Math.ceil(MAX_CHUNK_BYTES / 3) * 4;
const LATIN1_CHUNK_CHARS = 2048;
const CHECKSUM_MODULUS = 65521;

for (let index = 0; index < BASE64_ALPHABET.length; index++) {
    BASE64_DECODE[BASE64_ALPHABET.charCodeAt(index)] = index;
}

function decodeChar(code: number): number {
    return code < BASE64_DECODE.length ? BASE64_DECODE[code] : -1;
}

export function createPayload(length: number): number {
    if (!Number.isInteger(length) || length < 1 || length > MAX_PAYLOAD_BYTES) {
        throw new Error("bad payload length");
    }
    globalThis.__PAYLOAD = new Uint8Array(length);
    return globalThis.__PAYLOAD.length;
}

function validateChunkBounds(
    payload: Uint8Array | undefined,
    encoded: string,
    offset: number,
    expectedLength: number,
): asserts payload is Uint8Array {
    if (!payload) {
        throw new Error("invalid chunk bounds");
    }
    if (!Number.isInteger(offset) || offset < 0) {
        throw new Error("invalid chunk bounds");
    }
    if (
        !Number.isInteger(expectedLength) ||
        expectedLength < 1 ||
        expectedLength > MAX_CHUNK_BYTES
    ) {
        throw new Error("invalid chunk bounds");
    }
    if (offset + expectedLength > payload.length) {
        throw new Error("invalid chunk bounds");
    }
    if (
        encoded.length === 0 ||
        encoded.length > MAX_ENCODED_CHARS ||
        encoded.length % 4 !== 0
    ) {
        throw new Error("invalid chunk bounds");
    }
}

function decodeChunk(
    encoded: string,
    payload: Uint8Array,
    offset: number,
    end: number,
): number {
    let cursor = offset;
    for (let index = 0; index < encoded.length; index += 4) {
        const first = decodeChar(encoded.charCodeAt(index));
        const second = decodeChar(encoded.charCodeAt(index + 1));
        const thirdCode = encoded.charCodeAt(index + 2);
        const fourthCode = encoded.charCodeAt(index + 3);
        const third = thirdCode === 61 ? 0 : decodeChar(thirdCode);
        const fourth = fourthCode === 61 ? 0 : decodeChar(fourthCode);
        if (first < 0 || second < 0 || third < 0 || fourth < 0) {
            throw new Error("invalid base64 character");
        }
        const value = (first << 18) | (second << 12) | (third << 6) | fourth;
        payload[cursor++] = (value >>> 16) & 255;
        if (cursor < end) {
            payload[cursor++] = (value >>> 8) & 255;
        }
        if (cursor < end) {
            payload[cursor++] = value & 255;
        }
    }
    if (cursor !== end) {
        throw new Error("decoded size mismatch");
    }
    return cursor;
}

function chunkChecksum(payload: Uint8Array, offset: number, length: number): string {
    let sum = 0;
    let weighted = 0;
    for (let index = 0; index < length; index++) {
        const byte = payload[offset + index];
        sum += byte;
        weighted = (weighted + ((index & 255) + 1) * byte) % CHECKSUM_MODULUS;
    }
    return `${offset + length}:${sum}:${weighted}`;
}

export function writeBase64Chunk(
    encoded: string,
    offset: number,
    expectedLength: number,
): string {
    const payload = globalThis.__PAYLOAD;
    validateChunkBounds(payload, encoded, offset, expectedLength);
    decodeChunk(encoded, payload, offset, offset + expectedLength);
    return chunkChecksum(payload, offset, expectedLength);
}

export function retainBuffer(): number {
    const payload = globalThis.__PAYLOAD;
    if (!payload) {
        throw new Error("payload missing");
    }
    globalThis.__ABUF = payload.buffer;
    return payload.length;
}

// A rooted, flat Latin1 JSString exposes its data address naturally through
// the F-0614 callback stack. Never build it with repeated concatenation:
// that would copy O(n²) bytes and move the pointer between assignments.
function payloadParts(payload: Uint8Array): string[] {
    const parts: string[] = [];
    for (let offset = 0; offset < payload.length; offset += LATIN1_CHUNK_CHARS) {
        const chunk = payload.subarray(
            offset,
            Math.min(offset + LATIN1_CHUNK_CHARS, payload.length),
        );
        const part = String.fromCharCode(...chunk);
        for (let index = 0; index < chunk.length; index++) {
            if (part.charCodeAt(index) !== chunk[index]) {
                throw new Error(`Latin1 mismatch at ${offset + index}`);
            }
        }
        parts.push(part);
    }
    return parts;
}

function takePayloadParts(): { parts: string[]; length: number } {
    const payload = globalThis.__PAYLOAD;
    if (!payload) {
        throw new Error("payload or suffix missing");
    }
    const parts = payloadParts(payload);
    const length = payload.length;
    // Release the decoded payload buffer before allocating its joined string.
    globalThis.__PAYLOAD = undefined;
    globalThis.__ABUF = undefined;
    return { parts, length };
}

export function pinPayloadWithSuffix(): number {
    const suffix = globalThis.__TELSTR;
    if (typeof suffix !== "string" || suffix.length < 1) {
        throw new Error("payload or suffix missing");
    }
    const { parts, length: payloadLength } = takePayloadParts();
    const padLength = (8 - (payloadLength & 7)) & 7;
    if (padLength > 0) {
        parts.push("AAAAAAAA".slice(0, padLength));
    }
    parts.push(suffix);
    const text = parts.join("");
    if (text.length !== payloadLength + padLength + suffix.length) {
        throw new Error("Latin1 suffix length mismatch");
    }
    globalThis.__PSTR = text;
    return text.length;
}
