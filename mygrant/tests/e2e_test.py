#!/usr/bin/env python3
"""
End-to-end test for the Mygrant bridge (ODMCL mode).

Chain: OD client (this script) -> mygrant bridge -> GD5 test server

Tests:
1. OD Hello (type 1) -> GD5 join
2. OD Chat (type 4) -> GD5 chat
3. OD Orders (type 2) with move/recruit/upgrade -> GD5 submit with translated orders
4. GD5 state_update -> OD Delta (type 67) with scaled fields
"""

import json
import os
import signal
import socket
import struct
import subprocess
import sys
import time
import hashlib
import threading

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
BUILD_DIR = os.path.join(SCRIPT_DIR, "..", "build")
MYGRANT_BIN = os.path.join(BUILD_DIR, "mygrant")
GD5_SERVER = os.path.join(SCRIPT_DIR, "gd5_test_server.py")

GD5_PORT = 39475  # non-default to avoid conflicts
BRIDGE_WS_PORT = 28015  # bridge listens for OD clients here

failures = 0


def fail(msg):
    global failures
    failures += 1
    print(f"  FAIL: {msg}")


def ok(msg):
    print(f"  OK: {msg}")


# ── Minimal WebSocket client (RFC 6455) ──

def ws_connect(host, port, path="/"):
    """Connect and do WebSocket handshake. Returns raw socket."""
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.settimeout(5.0)
    s.connect((host, port))

    key = "dGhlIHNhbXBsZSBub25jZQ=="  # fixed key for testing
    req = (
        f"GET {path} HTTP/1.1\r\n"
        f"Host: {host}:{port}\r\n"
        f"Upgrade: websocket\r\n"
        f"Connection: Upgrade\r\n"
        f"Sec-WebSocket-Key: {key}\r\n"
        f"Sec-WebSocket-Version: 13\r\n"
        f"\r\n"
    )
    s.sendall(req.encode())

    # Read HTTP response headers
    resp = b""
    while b"\r\n\r\n" not in resp:
        chunk = s.recv(1024)
        if not chunk:
            raise ConnectionError("WebSocket handshake failed")
        resp += chunk

    if b"101" not in resp.split(b"\r\n")[0]:
        raise ConnectionError(f"WebSocket upgrade rejected: {resp[:200]}")

    return s


def ws_send_text(sock, text):
    """Send a text WebSocket frame."""
    data = text.encode("utf-8") if isinstance(text, str) else text
    frame = bytearray()
    frame.append(0x81)  # FIN + text opcode
    mask_key = b"\x01\x02\x03\x04"
    length = len(data)
    if length < 126:
        frame.append(0x80 | length)
    elif length < 65536:
        frame.append(0x80 | 126)
        frame.extend(struct.pack("!H", length))
    else:
        frame.append(0x80 | 127)
        frame.extend(struct.pack("!Q", length))
    frame.extend(mask_key)
    masked = bytearray(len(data))
    for i in range(len(data)):
        masked[i] = data[i] ^ mask_key[i % 4]
    frame.extend(masked)
    sock.sendall(frame)


def ws_send_binary(sock, data):
    """Send a binary WebSocket frame."""
    frame = bytearray()
    frame.append(0x82)  # FIN + binary opcode

    length = len(data)
    mask_key = b"\x01\x02\x03\x04"  # fixed mask for testing

    if length < 126:
        frame.append(0x80 | length)  # masked
    elif length < 65536:
        frame.append(0x80 | 126)
        frame.extend(struct.pack("!H", length))
    else:
        frame.append(0x80 | 127)
        frame.extend(struct.pack("!Q", length))

    frame.extend(mask_key)
    masked = bytearray(len(data))
    for i in range(len(data)):
        masked[i] = data[i] ^ mask_key[i % 4]
    frame.extend(masked)

    sock.sendall(frame)


def ws_recv(sock, timeout=5.0):
    """Receive a WebSocket frame. Returns (opcode, payload)."""
    sock.settimeout(timeout)
    try:
        hdr = sock.recv(2)
        if len(hdr) < 2:
            return None, None
    except socket.timeout:
        return None, None

    opcode = hdr[0] & 0x0F
    masked = bool(hdr[1] & 0x80)
    length = hdr[1] & 0x7F

    if length == 126:
        ext = sock.recv(2)
        length = struct.unpack("!H", ext)[0]
    elif length == 127:
        ext = sock.recv(8)
        length = struct.unpack("!Q", ext)[0]

    mask_key = None
    if masked:
        mask_key = sock.recv(4)

    payload = bytearray()
    while len(payload) < length:
        chunk = sock.recv(length - len(payload))
        if not chunk:
            break
        payload.extend(chunk)

    if masked and mask_key:
        for i in range(len(payload)):
            payload[i] ^= mask_key[i % 4]

    return opcode, bytes(payload)


# ── OD frame encoding ──

def encode_od_frame(msg_type, payload):
    """Encode an OD binary frame: u16 type | u32 payload_length | payload (LE)."""
    buf = struct.pack("<HI", msg_type, len(payload)) + payload
    return buf


def decode_od_frame(data):
    """Decode an OD binary frame. Returns (type, payload)."""
    if len(data) < 6:
        return None, None
    msg_type, total_len = struct.unpack("<HI", data[:6])
    payload = data[6:total_len]
    return msg_type, payload


# ── OD order JSON ──

def make_od_orders_json():
    """Build an OD mpSerializeOrders-style JSON payload."""
    orders = {
        "pendingMoveOrders": [
            {"fromProvince": 100, "toProvince": 101, "pct": 75,
             "countryId": 5, "troopType": -1},
            {"fromProvince": 200, "toProvince": 201, "pct": 50,
             "countryId": 5, "troopType": 0},
        ],
        "pendingRecruitments": [
            {"provinceId": 100, "count": 5000, "turnsRemaining": 1,
             "troopType": 0},
        ],
        "pendingUpgrades": [
            {"provinceId": 300, "type": "industry", "targetLevel": 5,
             "turnsRemaining": 1},
            {"provinceId": 400, "type": "fortification", "targetLevel": 3,
             "turnsRemaining": 1},
        ],
        "pendingArtilleryOrders": [
            {"fromProvince": 500, "targetProvince": 501, "ammoType": 2},
        ],
    }
    return json.dumps(orders).encode("utf-8")


def main():
    global failures

    # Check binaries exist
    if not os.path.isfile(MYGRANT_BIN):
        print(f"mygrant binary not found at {MYGRANT_BIN}")
        print("Run: cd mygrant && cmake --build build")
        sys.exit(1)

    print("=" * 60)
    print("Mygrant E2E Test (ODMCL mode)")
    print("=" * 60)

    gd5_proc = None
    bridge_proc = None
    ws_sock = None

    try:
        # 1. Start GD5 test server
        print("\n[1] Starting GD5 test server on port", GD5_PORT)
        gd5_proc = subprocess.Popen(
            [sys.executable, "-u", GD5_SERVER, "--port", str(GD5_PORT)],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            text=True
        )
        # Read output lines until we see the invite or timeout
        invite_line = None
        gd5_lines = []

        def read_gd5_output():
            nonlocal invite_line
            for line in iter(gd5_proc.stdout.readline, ""):
                line = line.rstrip()
                gd5_lines.append(line)
                if "Invite:" in line:
                    invite_line = line.split("Invite:")[1].strip()
                    break

        reader = threading.Thread(target=read_gd5_output, daemon=True)
        reader.start()
        reader.join(timeout=5.0)

        if gd5_proc.poll() is not None:
            print(f"GD5 server exited early")
            for l in gd5_lines:
                print(f"  {l}")
            sys.exit(1)

        for l in gd5_lines:
            print(f"  {l}")

        if not invite_line:
            print("  Could not get GD5 invite string (timeout)")
            sys.exit(1)
        print(f"  Invite: {invite_line[:60]}...")

        # 2. Start mygrant bridge in ODMCL mode
        print(f"\n[2] Starting mygrant bridge (ODMCL)")
        bridge_args = [MYGRANT_BIN, "odmcl",
             "--port", str(BRIDGE_WS_PORT),
             "--upstream", f"127.0.0.1:{GD5_PORT}"]
        if invite_line:
            bridge_args.extend(["--invite", invite_line])
        bridge_proc = subprocess.Popen(
            bridge_args,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            text=True
        )
        bridge_lines = []
        def read_bridge_output():
            for line in iter(bridge_proc.stdout.readline, ""):
                bridge_lines.append(line.rstrip())

        bridge_reader = threading.Thread(target=read_bridge_output, daemon=True)
        bridge_reader.start()
        time.sleep(2.0)
        if bridge_proc.poll() is not None:
            bridge_reader.join(timeout=1)
            print(f"Bridge exited early:")
            for l in bridge_lines:
                print(f"  {l}")
            sys.exit(1)
        print("  Bridge started")
        for l in bridge_lines:
            print(f"    {l}")

        # 3. Connect as OD client via WebSocket
        print(f"\n[3] Connecting as OD client to ws://127.0.0.1:{BRIDGE_WS_PORT}")
        try:
            ws_sock = ws_connect("127.0.0.1", BRIDGE_WS_PORT)
            ok("WebSocket connected")
        except Exception as e:
            fail(f"WebSocket connection failed: {e}")
            sys.exit(1)

        # 4. Bridge handshake: read challenge, send Hello binary, receive Welcome
        print("\n[4] Bridge handshake")
        # The bridge sends a text challenge immediately after WS accept.
        # Then it waits for either a text Hello or a binary Hello.
        # We send a binary OD Hello frame (type 1) which the bridge accepts.
        # Then it sends the Welcome.
        time.sleep(0.5)  # Let bridge send challenge

        # 4a. Read the challenge text frame from bridge
        opcode, data = ws_recv(ws_sock, timeout=5.0)
        if opcode == 1 and data:  # text frame
            challenge = data.decode("utf-8", errors="replace")
            ok(f"Received challenge: {challenge[:60]}...")
        elif opcode is not None:
            # May have received something else; log it
            print(f"    Got opcode={opcode}, {len(data) if data else 0} bytes")
        else:
            # Timeout — the challenge may have been missed in the WS buffer.
            # Try sending the Hello anyway.
            print("    Challenge not received (timeout), continuing anyway")

        # 4b. Send OD Hello binary frame (type 1) — bridge accepts it
        hello_payload = b"OD Player\x00"
        ws_send_binary(ws_sock, encode_od_frame(1, hello_payload))
        ok("Sent binary Hello (type 1)")
        time.sleep(2.0)

        # 4c. Receive Welcome binary frame (type 64)
        # May need to drain multiple frames
        welcome_ok = False
        for _ in range(5):
            opcode, data = ws_recv(ws_sock, timeout=5.0)
            if data and len(data) >= 6:
                rtype, rpayload = decode_od_frame(data)
                if rtype == 64:
                    ok(f"Received Welcome (type 64), {len(rpayload)} bytes")
                    welcome_ok = True
                    break
                else:
                    print(f"    Skipping frame type {rtype}")
            else:
                break
        if not welcome_ok:
            fail("No Welcome (type 64) received")

        # 5. Send OD Chat (type 4)
        print("\n[5] Sending OD Chat (type 4)")
        chat_payload = b"Hello from OD!"
        ws_send_binary(ws_sock, encode_od_frame(4, chat_payload))
        time.sleep(0.3)
        ok("Chat sent")

        # 6. Send OD Orders (type 2) with gameplay orders
        print("\n[6] Sending OD Orders (type 2) with move/recruit/upgrade/artillery")
        orders_payload = make_od_orders_json()
        print(f"    Payload: {len(orders_payload)} bytes")
        ws_send_binary(ws_sock, encode_od_frame(2, orders_payload))
        time.sleep(2.0)

        # 7. Check if we got a response back (GD5 state_update -> OD Delta)
        print("\n[7] Checking for GD5 state_update -> OD Delta response")
        # May receive the forwarded 'ok' first (type 0), skip it.
        opcode, data = ws_recv(ws_sock, timeout=5.0)
        if data and len(data) >= 6:
            rtype, _ = decode_od_frame(data)
            if rtype != 67:
                print(f"    Skipping non-Delta frame (type {rtype}), reading again")
                opcode, data = ws_recv(ws_sock, timeout=5.0)
        if data and len(data) >= 6:
            rtype, rpayload = decode_od_frame(data)
            if rtype == 67:
                ok(f"Received OD Delta (type 67), {len(rpayload)} bytes")
                # Decode turn header
                if len(rpayload) >= 8:
                    turn, prov_count, ship_count, army_count = struct.unpack("<HHHH", rpayload[:8])
                    print(f"    Turn={turn}, provinces={prov_count}, ships={ship_count}, armies={army_count}")
                    if prov_count == 2:
                        ok("Province count matches (2 provinces from state_update)")
                    else:
                        fail(f"Expected 2 provinces, got {prov_count}")
            else:
                fail(f"Expected OD Delta (type 67), got type {rtype}")
        else:
            print("    No Delta response received (bridge may not forward state_update back)")

        # 8. Read bridge stdout for order translation logs
        print("\n[8] Checking bridge logs")
        time.sleep(1.0)
        bridge_proc.send_signal(signal.SIGTERM)
        bridge_reader.join(timeout=3)

        for l in bridge_lines:
            print(f"    {l}")

        found_orders = any("Orders -> submit" in l for l in bridge_lines)
        found_hello = any("GD5 join" in l for l in bridge_lines)
        found_chat = any("Chat -> chat" in l for l in bridge_lines)
        found_gd5_connect = any("GD5" in l and "onnect" in l for l in bridge_lines)

        if found_gd5_connect:
            ok("Bridge connected to GD5 server")
        else:
            fail("Bridge did not connect to GD5 server")

        if found_hello:
            ok("Bridge sent GD5 join")
        else:
            fail("No 'GD5 join' in bridge output")

        if found_chat:
            ok("Bridge translated OD Chat -> GD5 chat")
        else:
            fail("No 'Chat -> chat' in bridge output")

        if found_orders:
            ok("Bridge translated OD Orders -> GD5 submit")
        else:
            fail("No 'Orders -> submit' in bridge output")

        found_delta = any("OD Delta" in l for l in bridge_lines)
        if found_delta:
            ok("Bridge translated GD5 state_update -> OD Delta")
        else:
            # Print GD5 server logs for debugging
            print("\n    GD5 server logs:")
            for l in gd5_lines:
                print(f"      {l}")
            fail("No 'OD Delta' in bridge output (GD5 state_update not forwarded)")

    except Exception as e:
        fail(f"Unexpected error: {e}")
        import traceback
        traceback.print_exc()

    finally:
        # Cleanup
        if ws_sock:
            try:
                ws_sock.close()
            except Exception:
                pass
        if bridge_proc and bridge_proc.poll() is None:
            bridge_proc.terminate()
            bridge_proc.wait(timeout=3)
        if gd5_proc and gd5_proc.poll() is None:
            gd5_proc.terminate()
            gd5_proc.wait(timeout=3)

    print("\n" + "=" * 60)
    if failures == 0:
        print("ALL CHECKS PASSED")
    else:
        print(f"{failures} FAILURE(S)")
    print("=" * 60)
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
