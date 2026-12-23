// Request bodies are cut off at their limit while they are read, and Discord
// interactions are refused once stale.
//
// readJson used to check Content-Length and then buffer the whole body: a
// chunked request declares no length, so the limit was only applied after
// everything had arrived. And a signed Discord interaction stayed valid
// forever, so a captured one could be sent again.

import { describe, expect, it } from "vitest";
import { readJson, readTextCapped } from "../src/http.js";
import { INTERACTION_MAX_AGE_S, verifyInteraction } from "../src/lfg/discord.js";
import type { Env } from "../src/env.js";

/** A body with no Content-Length, delivered in pieces, as a chunked upload is. */
function chunked(pieces: string[]): Request {
    const enc = new TextEncoder();
    let pulled = 0;
    const body = new ReadableStream<Uint8Array>({
        pull(c) {
            if (pulled < pieces.length) c.enqueue(enc.encode(pieces[pulled++]));
            else c.close();
        },
    });
    return new Request("https://x.test/", { method: "POST", body, duplex: "half" } as RequestInit);
}

describe("readTextCapped", () => {
    it("reads a body under the limit", async () => {
        expect(await readTextCapped(chunked(["ab", "cd"]), 8)).toBe("abcd");
    });
    it("stops a chunked body at the limit", async () => {
        let served = 0;
        const body = new ReadableStream<Uint8Array>({
            pull(c) { served++; c.enqueue(new Uint8Array(1024)); },   // never ends
        });
        const req = new Request("https://x.test/", { method: "POST", body, duplex: "half" } as RequestInit);
        expect(await readTextCapped(req, 4096)).toBeNull();
        expect(served).toBeLessThan(10);   // it stopped, rather than reading forever
    });
    it("refuses a declared length over the limit without reading", async () => {
        const req = new Request("https://x.test/", {
            method: "POST", body: "x".repeat(100), headers: { "content-length": "100" },
        });
        expect(await readTextCapped(req, 10)).toBeNull();
    });
    it("readJson goes through the same cap", async () => {
        expect(await readJson(chunked(['{"a":', "1}"]), 64)).toEqual({ a: 1 });
        expect(await readJson(chunked(['{"a":"', "x".repeat(100), '"}']), 64)).toBeNull();
    });
});

describe("verifyInteraction freshness", () => {
    async function signed(timestamp: string) {
        const pair = (await crypto.subtle.generateKey({ name: "Ed25519" }, true, ["sign", "verify"])) as CryptoKeyPair;
        const pub = new Uint8Array((await crypto.subtle.exportKey("raw", pair.publicKey)) as ArrayBuffer);
        const body = '{"type":1}';
        const sig = new Uint8Array(await crypto.subtle.sign("Ed25519", pair.privateKey,
            new TextEncoder().encode(timestamp + body)));
        const hex = (b: Uint8Array) => Array.from(b, (x) => x.toString(16).padStart(2, "0")).join("");
        const req = new Request("https://x.test/", {
            method: "POST", body,
            headers: { "x-signature-ed25519": hex(sig), "x-signature-timestamp": timestamp },
        });
        return { req, env: { DISCORD_PUBLIC_KEY: hex(pub) } as unknown as Env, body };
    }
    it("accepts a fresh, correctly signed interaction", async () => {
        const { req, env, body } = await signed(String(Math.floor(Date.now() / 1000)));
        expect(await verifyInteraction(req, env)).toBe(body);
    });
    it("refuses a correctly signed one that is stale", async () => {
        const old = Math.floor(Date.now() / 1000) - INTERACTION_MAX_AGE_S - 60;
        const { req, env } = await signed(String(old));
        expect(await verifyInteraction(req, env)).toBeNull();
    });
    it("refuses a timestamp that is not a number", async () => {
        const { req, env } = await signed("yesterday");
        expect(await verifyInteraction(req, env)).toBeNull();
    });
});
