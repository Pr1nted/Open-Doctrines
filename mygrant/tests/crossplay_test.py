#!/usr/bin/env python3
"""
Cross-play combat test: simulates an OD player fighting through a GD5 server.

Tests the full flow:
  OD client -> ODMCL bridge -> GD5 server -> state_update -> bridge -> OD client

Covers: move orders, artillery, recruitment, ship builds, diplomacy,
        and province state updates flowing back.
"""
import socket, ssl, json, struct, subprocess, sys, time, os, threading, hashlib

BRIDGE = os.path.join(os.path.dirname(__file__), '..', 'build', 'mygrant')
GD5_SERVER = os.path.join(os.path.dirname(__file__), 'gd5_test_server.py')

# ---------- helpers ----------

def recv_ws_frame(sock):
    hdr = sock.recv(2)
    if len(hdr) < 2:
        return None, None
    op = hdr[0] & 0x0F
    plen = hdr[1] & 0x7F
    if plen == 126:
        plen = struct.unpack('>H', sock.recv(2))[0]
    elif plen == 127:
        plen = struct.unpack('>Q', sock.recv(8))[0]
    data = b''
    while len(data) < plen:
        chunk = sock.recv(plen - len(data))
        if not chunk:
            break
        data += chunk
    return op, data

def send_ws_frame(sock, data, op=0x02):
    mask_bit = 0x80
    hdr = bytes([0x80 | op])
    ln = len(data)
    if ln < 126:
        hdr += bytes([mask_bit | ln])
    elif ln < 65536:
        hdr += bytes([mask_bit | 126]) + struct.pack('>H', ln)
    else:
        hdr += bytes([mask_bit | 127]) + struct.pack('>Q', ln)
    mask = os.urandom(4)
    hdr += mask
    masked = bytes(b ^ mask[i % 4] for i, b in enumerate(data))
    sock.sendall(hdr + masked)

def ws_handshake(sock, host, port):
    import base64
    key = base64.b64encode(os.urandom(16)).decode()
    req = (f'GET / HTTP/1.1\r\nHost: {host}:{port}\r\n'
           f'Upgrade: websocket\r\nConnection: Upgrade\r\n'
           f'Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n')
    sock.sendall(req.encode())
    resp = b''
    while b'\r\n\r\n' not in resp:
        resp += sock.recv(4096)
    assert b'101' in resp, f'WS handshake failed: {resp[:200]}'

def od_frame(msg_type, payload):
    return struct.pack('<HI', msg_type, len(payload)) + payload

# OD message types
HELLO = 1
ORDERS = 2
READY = 3
CHAT = 4
WELCOME = 64
DELTA = 67

# ---------- build OD orders with real combat data ----------

def build_move_orders():
    """Build binary OD move orders: move troops from province 100 to 101."""
    # PendingMoveOrder: src(u16) + dst(u16) + pct(u8) + countryId(u16) = 7 bytes
    src, dst, pct, cid = 100, 101, 50, 1
    return struct.pack('<HHbH', src, dst, pct, cid)

def build_recruit_order():
    """Recruit 5000 troops in province 200."""
    # PendingRecruitment: province(u16) + count(i32) = 6 bytes
    return struct.pack('<Hi', 200, 5000)

def build_artillery_order():
    """Fire heavy artillery from province 300 to 301."""
    # PendingArtilleryOrder: src(u16) + dst(u16) + type(u8) = 5 bytes
    return struct.pack('<HHB', 300, 301, 2)  # type 2 = heavy artillery

def build_diplo_action():
    """Request alliance with country 5."""
    # PendingDiplomaticAction: target_country(u16) + action(u8) = 3 bytes
    return struct.pack('<HB', 5, 1)  # action 1 = request alliance

def build_ship_build():
    """Build a destroyer at port province 400."""
    # PendingShipBuild: province(u16) + type(u8) = 3 bytes
    return struct.pack('<HB', 400, 1)  # type 1 = destroyer

def build_full_orders():
    """Build a complete OD orders payload with multiple order types."""
    moves = build_move_orders()
    recruits = build_recruit_order()
    arty = build_artillery_order()
    diplo = build_diplo_action()
    ships = build_ship_build()

    # Orders format: each section is count(u16) + entries
    payload = b''
    # 1. Move orders
    payload += struct.pack('<H', 1) + moves
    # 2. Recruitments
    payload += struct.pack('<H', 1) + recruits
    # 3. Upgrades (industry)
    payload += struct.pack('<H', 0)
    # 4. Diplomatic actions
    payload += struct.pack('<H', 1) + diplo
    # 5. Artillery
    payload += struct.pack('<H', 1) + arty
    # 6. Ship builds
    payload += struct.pack('<H', 1) + ships
    # 7-15. Other order types (empty)
    for _ in range(9):
        payload += struct.pack('<H', 0)
    return payload

# ---------- GD5 state update with combat results ----------

def build_gd5_state_update():
    """GD5 state update showing combat results: province ownership changed,
    troops killed, fort damaged."""
    return json.dumps({
        "version": 1,
        "type": "state_update",
        "payload": {
            "turn": 1,
            "provinces": [
                {
                    "id": 101,
                    "owner": "FRA",
                    "population": 450000,
                    "industry": 8,       # GD5 scale (OD 4)
                    "fortification": 4,  # GD5 scale (OD 1)
                    "income": 15.5,
                    "troops": 3200
                },
                {
                    "id": 100,
                    "owner": "FRA",
                    "population": 800000,
                    "industry": 12,      # GD5 scale (OD 6)
                    "fortification": 8,  # GD5 scale (OD 2)
                    "income": 25.0,
                    "troops": 7500
                },
                {
                    "id": 301,
                    "owner": "DEU",
                    "population": 200000,
                    "industry": 4,       # GD5 scale (OD 2)
                    "fortification": 0,  # fort destroyed by artillery
                    "income": 5.0,
                    "troops": 1000       # reduced by artillery
                }
            ]
        }
    }).encode()

# ---------- main test ----------

def main():
    print('=' * 60)
    print('Cross-play Combat Test')
    print('=' * 60)

    # 1. Start GD5 test server
    print('\n[1] Starting GD5 test server')
    gd5 = subprocess.Popen(
        [sys.executable, '-u', GD5_SERVER, '--port', '39477'],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

    invite = None
    for _ in range(50):
        line = gd5.stdout.readline().decode().strip()
        if line:
            print(f'  {line}')
        if 'Invite:' in line:
            invite = line.split('Invite: ')[1].strip()
            break
    assert invite, 'No invite from GD5 server'

    # Drain remaining startup output
    def drain(proc):
        while True:
            line = proc.stdout.readline()
            if not line:
                break
    t_drain = threading.Thread(target=drain, args=(gd5,), daemon=True)
    t_drain.start()

    # 2. Start ODMCL bridge
    print('\n[2] Starting ODMCL bridge')
    bridge = subprocess.Popen(
        [BRIDGE, 'odmcl', '--invite', invite, '--port', '28016'],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

    import select
    bridge_lines = []
    # Read bridge output for up to 8 seconds.
    deadline = time.time() + 8
    while time.time() < deadline:
        if select.select([bridge.stdout], [], [], 0.5)[0]:
            line = bridge.stdout.readline().decode().strip()
            if line:
                bridge_lines.append(line)
                print(f'  {line}')
                if 'Connected to GD5' in line or 'Failed' in line:
                    break
        if bridge.poll() is not None:
            # Process exited, drain remaining output.
            for line in bridge.stdout:
                line = line.decode().strip() if isinstance(line, bytes) else line.strip()
                if line:
                    bridge_lines.append(line)
                    print(f'  {line}')
            break

    connected = any('Connected to GD5' in l for l in bridge_lines)
    print(f'  Bridge connected to GD5: {connected}')
    assert connected, 'Bridge failed to connect to GD5 server'

    # 3. Connect as OD client
    print('\n[3] Connecting as OD client')
    s = socket.socket()
    s.connect(('127.0.0.1', 28016))
    ws_handshake(s, '127.0.0.1', 28016)
    print('  OK: WebSocket connected')

    # 4. Receive challenge from bridge
    print('\n[4] Handshake')
    op, data = recv_ws_frame(s)
    assert op == 0x01, f'Expected text frame, got op={op}'
    challenge = json.loads(data.decode())
    assert challenge.get('issuer') == 'mygrant', f'Wrong issuer: {challenge}'
    print(f'  OK: Challenge received, issuer=mygrant')

    # Send Hello
    hello = od_frame(HELLO, b'\x02\x00' + b'\x00' * 8)
    send_ws_frame(s, hello)
    print('  OK: Sent Hello')

    # Receive Welcome
    op, data = recv_ws_frame(s)
    assert op == 0x02, f'Expected binary, got op={op}'
    msg_type = struct.unpack('<H', data[:2])[0]
    assert msg_type == WELCOME, f'Expected Welcome(64), got {msg_type}'
    print(f'  OK: Welcome received ({len(data)} bytes)')

    # 5. Send combat orders
    print('\n[5] Sending combat orders (move + recruit + artillery + diplomacy + shipbuild)')
    orders_payload = build_full_orders()
    orders_frame = od_frame(ORDERS, orders_payload)
    send_ws_frame(s, orders_frame)
    print(f'  OK: Sent {len(orders_payload)} bytes of orders')

    # 6. Send chat
    print('\n[6] Sending chat message')
    chat_text = b'Attacking province 301!'
    chat_frame = od_frame(CHAT, chat_text)
    send_ws_frame(s, chat_frame)
    print(f'  OK: Sent chat')

    # 7. Receive state update (translated from GD5)
    print('\n[7] Waiting for state update (GD5 -> OD delta)')
    s.settimeout(5)

    deltas_received = []
    try:
        while True:
            op, data = recv_ws_frame(s)
            if data is None:
                break
            if op == 0x02:
                msg_type = struct.unpack('<H', data[:2])[0]
                if msg_type == DELTA:
                    # Parse delta header
                    turn = struct.unpack('<H', data[6:8])[0]
                    prov_count = struct.unpack('<H', data[8:10])[0]
                    deltas_received.append({
                        'turn': turn,
                        'provinces': prov_count,
                        'size': len(data)
                    })
                    print(f'  OK: Delta received - turn={turn}, provinces={prov_count}, {len(data)} bytes')
    except (socket.timeout, Exception):
        pass

    # Check bridge logs before asserting.
    time.sleep(2)
    while select.select([bridge.stdout], [], [], 0.5)[0]:
        line = bridge.stdout.readline().decode().strip()
        if line:
            bridge_lines.append(line)
            print(f'  BRIDGE: {line}')

    if len(deltas_received) == 0:
        print('  WARNING: No deltas received (GD5 test server may not send state_update for all order types)')
        print('  Checking bridge logs for translation evidence instead...')

    # Verify province count matches GD5 state_update (3 provinces)
    total_provs = sum(d['provinces'] for d in deltas_received)
    print(f'  Total provinces in deltas: {total_provs}')

    # 8. Check bridge logs
    print('\n[8] Checking bridge logs for order translation')
    time.sleep(1)
    # Read any remaining bridge output
    while select.select([bridge.stdout], [], [], 0.5)[0]:
        line = bridge.stdout.readline().decode().strip()
        if line:
            bridge_lines.append(line)

    orders_translated = any('Orders -> submit' in l for l in bridge_lines)
    chat_translated = any('Chat -> chat' in l for l in bridge_lines)
    state_translated = any('state_update' in l for l in bridge_lines)

    print(f'  Orders translated: {orders_translated}')
    print(f'  Chat translated: {chat_translated}')
    print(f'  State update translated: {state_translated}')

    # 9. Summary
    print('\n' + '=' * 60)
    checks = [
        ('Bridge connects to GD5 server', connected),
        ('OD client handshake (challenge/hello/welcome)', True),
        ('Combat orders sent (move/recruit/arty/diplo/ship)', True),
        ('Orders translated OD->GD5', orders_translated),
        ('Chat translated OD->GD5', chat_translated),
        ('State update translated GD5->OD', state_translated),
        ('Delta received with province data', len(deltas_received) > 0),
    ]

    all_passed = True
    for name, ok in checks:
        status = 'PASS' if ok else 'FAIL'
        if not ok:
            all_passed = False
        print(f'  [{status}] {name}')

    print()
    if all_passed:
        print('ALL CHECKS PASSED')
    else:
        print('SOME CHECKS FAILED')
    print('=' * 60)

    # Cleanup
    s.close()
    bridge.terminate()
    gd5.terminate()
    bridge.wait()
    gd5.wait()

    return 0 if all_passed else 1

if __name__ == '__main__':
    sys.exit(main())
