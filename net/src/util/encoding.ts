// Byte/string conversions. Base64url everywhere, never plain base64: these
// values travel in URLs, in KV keys and in a token's dot-separated segments,
// and '+' '/' '=' break at least one of those in every case.

export function utf8(s: string): Uint8Array {
    return new TextEncoder().encode(s);
}

export function fromUtf8(b: Uint8Array): string {
    return new TextDecoder().decode(b);
}

export function b64urlEncode(bytes: Uint8Array): string {
    let s = "";
    for (const byte of bytes) s += String.fromCharCode(byte);
    return trimEnd(btoa(s).replaceAll("+", "-").replaceAll("/", "_"), "=");
}

// Throws on anything that is not valid base64url. Callers on the request path
// must treat that as a 400, never as a 500 -- every one of these inputs is
// attacker-controlled.
export function b64urlDecode(s: string): Uint8Array {
    if (!onlyChars(s, B64URL)) throw new Error("not base64url");
    const padded = s.replaceAll("-", "+").replaceAll("_", "/") +
        "=".repeat((4 - (s.length % 4)) % 4);
    const bin = atob(padded);
    const out = new Uint8Array(bin.length);
    for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
    return out;
}

export function b64urlJson(value: unknown): string {
    return b64urlEncode(utf8(JSON.stringify(value)));
}

// ---------------------------------------------------------- characters ----
//
// What this service checks its input against, without regular expressions.
// Every check walks UTF-16 code units -- what a regex without the `u` flag
// walks -- so half of a surrogate pair is one unit and is in no set here.
//
// The tests take String(s) first, as RegExp.prototype.test does: a value typed
// `string` but parsed out of JSON can be a number at run time, and a check
// that read `.length` off a number would pass everything.

export const DIGITS = "0123456789";
export const LOWER = "abcdefghijklmnopqrstuvwxyz";
export const UPPER = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
export const ALNUM = UPPER + LOWER + DIGITS;
export const HEX_LOWER = DIGITS + "abcdef";
/** The base64url alphabet, without padding. */
export const B64URL = ALNUM + "_-";

/** Every unit of `s` is one of `chars`. True for "": check the length too. */
export function onlyChars(value: string, chars: string): boolean {
    const s = String(value);
    for (let i = 0; i < s.length; i++) if (!chars.includes(s[i]!)) return false;
    return true;
}

/** `s` is `min`..`max` units long, every one of them from `chars`. */
export function charsBetween(value: string, chars: string, min: number, max: number): boolean {
    const s = String(value);
    return s.length >= min && s.length <= max && onlyChars(s, chars);
}

/** Some unit of `s` is one of `chars`. */
export function anyChar(value: string, chars: string): boolean {
    const s = String(value);
    for (let i = 0; i < s.length; i++) if (chars.includes(s[i]!)) return true;
    return false;
}

/** `s` without any trailing run of `ch` (a single character). */
export function trimEnd(s: string, ch: string): string {
    let end = s.length;
    while (end > 0 && s[end - 1] === ch) end--;
    return s.slice(0, end);
}

/** A-Z to a-z and nothing else: what a regex's `i` flag does to ASCII. */
export function asciiLower(s: string): string {
    let out = "";
    for (let i = 0; i < s.length; i++) {
        const c = s.charCodeAt(i);
        out += c >= 65 && c <= 90 ? String.fromCharCode(c + 32) : s[i]!;
    }
    return out;
}

/**
 * Drop C0 controls and DEL, keeping tab, newline and carriage return:
 * U+0000-0008, U+000B, U+000C, U+000E-001F and U+007F go.
 */
export function stripControls(s: string): string {
    let out = "";
    for (let i = 0; i < s.length; i++) {
        const c = s.charCodeAt(i);
        if (c <= 0x08 || c === 0x0b || c === 0x0c || (c >= 0x0e && c <= 0x1f) || c === 0x7f) continue;
        out += s[i]!;
    }
    return out;
}
