// SHA-256 over the pinned Uint8Array. QuickJS 1.18.12 saturates some
// unsigned-32 numeric conversions; additions are composed from 16-bit halves.
import type {} from "./types";

const ROUND_CONSTANTS = [
    1116352408, 1899447441, -1245643825, -373957723, 961987163, 1508970993,
    -1841331548, -1424204075, -670586216, 310598401, 607225278, 1426881987,
    1925078388, -2132889090, -1680079193, -1046744716, -459576895, -272742522,
    264347078, 604807628, 770255983, 1249150122, 1555081692, 1996064986,
    -1740746414, -1473132947, -1341970488, -1084653625, -958395405, -710438585,
    113926993, 338241895, 666307205, 773529912, 1294757372, 1396182291,
    1695183700, 1986661051, -2117940946, -1838011259, -1564481375, -1474664885,
    -1035236496, -949202525, -778901479, -694614492, -200395387, 275423344,
    430227734, 506948616, 659060556, 883997877, 958139571, 1322822218, 1537002063,
    1747873779, 1955562222, 2024104815, -2067236844, -1933114872, -1866530822,
    -1538233109, -1090935817, -965641998,
];
const INITIAL_HASH = [
    1779033703, -1150833019, 1013904242, -1521486534, 1359893119, -1694144372,
    528734635, 1541459225,
];
const MESSAGE_WORDS = 64;

function add32(left: number, right: number): number {
    const low = (left & 0xffff) + (right & 0xffff);
    return (
        ((((left >>> 16) + (right >>> 16) + (low >>> 16)) & 0xffff) << 16) |
        (low & 0xffff)
    );
}

function rotateRight(value: number, bits: number): number {
    return (value >>> bits) | (value << (32 - bits));
}

function compressBlock(
    hash: number[],
    words: Int32Array,
    payload: Uint8Array,
    block: number,
    blockCount: number,
): void {
    const byteLength = payload.length;
    const bitLength = byteLength * 8;
    const base = block * 64;

    function messageByte(position: number): number {
        if (position < byteLength) {
            return payload[position];
        }
        if (position === byteLength) {
            return 128;
        }
        if (position < blockCount * 64 - 8) {
            return 0;
        }
        const shift = (blockCount * 64 - 1 - position) * 8;
        if (shift >= 32) {
            return 0;
        }
        return (bitLength >>> shift) & 255;
    }

    for (let index = 0; index < 16; index++) {
        const position = base + index * 4;
        words[index] =
            (messageByte(position) << 24) |
            (messageByte(position + 1) << 16) |
            (messageByte(position + 2) << 8) |
            messageByte(position + 3);
    }
    for (let index = 16; index < MESSAGE_WORDS; index++) {
        const first = words[index - 15];
        const second = words[index - 2];
        const sigma0 = rotateRight(first, 7) ^ rotateRight(first, 18) ^ (first >>> 3);
        const sigma1 = rotateRight(second, 17) ^ rotateRight(second, 19) ^ (second >>> 10);
        words[index] = add32(
            add32(add32(words[index - 16], sigma0), words[index - 7]),
            sigma1,
        );
    }

    let a = hash[0];
    let b = hash[1];
    let c = hash[2];
    let d = hash[3];
    let e = hash[4];
    let f = hash[5];
    let g = hash[6];
    let h = hash[7];

    for (let index = 0; index < MESSAGE_WORDS; index++) {
        const sigma1 = rotateRight(e, 6) ^ rotateRight(e, 11) ^ rotateRight(e, 25);
        const choose = (e & f) ^ (~e & g);
        const temp1 = add32(
            add32(add32(add32(h, sigma1), choose), ROUND_CONSTANTS[index]),
            words[index],
        );
        const sigma0 = rotateRight(a, 2) ^ rotateRight(a, 13) ^ rotateRight(a, 22);
        const majority = (a & b) ^ (a & c) ^ (b & c);
        const temp2 = add32(sigma0, majority);
        h = g;
        g = f;
        f = e;
        e = add32(d, temp1);
        d = c;
        c = b;
        b = a;
        a = add32(temp1, temp2);
    }
    hash[0] = add32(hash[0], a);
    hash[1] = add32(hash[1], b);
    hash[2] = add32(hash[2], c);
    hash[3] = add32(hash[3], d);
    hash[4] = add32(hash[4], e);
    hash[5] = add32(hash[5], f);
    hash[6] = add32(hash[6], g);
    hash[7] = add32(hash[7], h);
}

export function sha256(): string {
    const payload = globalThis.__PAYLOAD;
    if (!payload) {
        throw new Error("payload missing");
    }
    const hash = [...INITIAL_HASH];
    const words = new Int32Array(MESSAGE_WORDS);
    const blockCount = Math.floor((payload.length + 72) / 64);
    for (let block = 0; block < blockCount; block++) {
        compressBlock(hash, words, payload, block, blockCount);
    }
    let digest = "";
    for (let index = 0; index < hash.length; index++) {
        digest +=
            (hash[index] >>> 16).toString(16).padStart(4, "0") +
            (hash[index] & 0xffff).toString(16).padStart(4, "0");
    }
    return digest;
}
