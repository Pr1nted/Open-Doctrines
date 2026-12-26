#!/usr/bin/env python3
"""
Minimal GD5 test server for Mygrant cross-play testing.

Speaks the GD5 real-time protocol: TLS TCP with 4-byte big-endian
length-prefixed JSON frames. Self-signed ECDSA P-256 certificate.

Usage:
    python3 tests/gd5_test_server.py [--port PORT]

The server prints a gd5rt: invite string on startup. Feed it to
the Mygrant bridge with --invite.
"""

import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import secrets
import socket
import ssl
import struct
import sys
import tempfile
import time
import threading

PROTOCOL_VERSION = 1
GAME_VERSION = "v50"
DEFAULT_PORT = 38475


def generate_self_signed_cert(cert_path, key_path):
    """Generate a self-signed ECDSA P-256 certificate."""
    try:
        from cryptography import x509
        from cryptography.x509.oid import NameOID
        from cryptography.hazmat.primitives import hashes, serialization
        from cryptography.hazmat.primitives.asymmetric import ec
        import datetime

        key = ec.generate_private_key(ec.SECP256R1())
        subject = issuer = x509.Name([
            x509.NameAttribute(NameOID.COMMON_NAME, "Greater Diplomacy 5 Real-Time"),
            x509.NameAttribute(NameOID.ORGANIZATION_NAME, "Mygrant Test"),
        ])
        cert = (
            x509.CertificateBuilder()
            .subject_name(subject)
            .issuer_name(issuer)
            .public_key(key.public_key())
            .serial_number(x509.random_serial_number())
            .not_valid_before(datetime.datetime.utcnow() - datetime.timedelta(minutes=1))
            .not_valid_after(datetime.datetime.utcnow() + datetime.timedelta(days=2))
            .sign(key, hashes.SHA256())
        )
        with open(cert_path, "wb") as f:
            f.write(cert.public_bytes(serialization.Encoding.PEM))
        with open(key_path, "wb") as f:
            f.write(key.private_bytes(
                serialization.Encoding.PEM,
                serialization.PrivateFormat.TraditionalOpenSSL,
                serialization.NoEncryption()
            ))
        # Return DER for fingerprinting.
        return cert.public_bytes(serialization.Encoding.DER)
    except ImportError:
        # Fallback: use openssl command.
        os.system(
            f"openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 "
            f"-keyout {key_path} -out {cert_path} -days 2 -nodes "
            f'-subj "/CN=Greater Diplomacy 5 Real-Time/O=Mygrant Test" 2>/dev/null'
        )
        with open(cert_path, "rb") as f:
            pem = f.read()
        # Convert PEM -> DER for fingerprinting.
        import subprocess
        result = subprocess.run(
            ["openssl", "x509", "-in", cert_path, "-outform", "DER"],
            capture_output=True
        )
        return result.stdout


def cert_fingerprint(der_bytes):
    return hashlib.sha256(der_bytes).hexdigest()


_server_session_id = ""

_conn_locks = {}
_conn_locks_guard = threading.Lock()

def send_frame(conn, msg_dict):
    """Send a GD5 protocol frame, serialized per connection."""
    msg_dict.setdefault("game_version", GAME_VERSION)
    msg_dict.setdefault("session_id", _server_session_id)
    data = json.dumps(msg_dict).encode("utf-8")
    with _conn_locks_guard:
        if conn not in _conn_locks:
            _conn_locks[conn] = threading.Lock()
        lock = _conn_locks[conn]
    with lock:
        conn.sendall(struct.pack("!I", len(data)) + data)


def recv_frame(conn):
    """Receive a GD5 protocol frame. Returns parsed dict or None."""
    raw_len = b""
    while len(raw_len) < 4:
        chunk = conn.recv(4 - len(raw_len))
        if not chunk:
            return None
        raw_len += chunk
    length = struct.unpack("!I", raw_len)[0]
    if length > 64 * 1024 * 1024:
        return None
    data = b""
    while len(data) < length:
        chunk = conn.recv(min(length - len(data), 1024 * 1024))
        if not chunk:
            return None
        data += chunk
    return json.loads(data.decode("utf-8"))


class Gd5TestServer:
    def __init__(self, host="127.0.0.1", port=DEFAULT_PORT):
        self.host = host
        self.port = port
        self.session_id = secrets.token_hex(16)
        global _server_session_id
        _server_session_id = self.session_id
        self.players = {}  # player_id -> {name, country_id, ready, conn}
        self.next_player_id = 1
        self.phase = "LOBBY"
        self.turn = 0
        self.countries = [f"Country {i}" for i in range(1, 11)]
        self.running = False
        self._lock = threading.Lock()
        self._conn_locks = {}  # conn -> Lock, prevents concurrent writes
        self._map_bundle = None
        self._load_map_bundle()

    def _load_map_bundle(self):
        """Load a real GD5 map so clients can enter gameplay."""
        gd5_dir = os.environ.get("GD5_DIR", "")
        if not gd5_dir:
            script = Path(__file__).resolve()
            candidate = script.parent.parent.parent.parent / "bench-competitors" / "gd5-release"
            if candidate.is_dir():
                gd5_dir = str(candidate)
        if not gd5_dir:
            print("[GD5] No GD5_DIR set and no gd5-release found — no map bundle")
            return
        map_dir = Path(gd5_dir) / "base_maps" / "Europe"
        if not map_dir.is_dir():
            print(f"[GD5] Map dir {map_dir} not found")
            return
        try:
            raw_map = json.loads((map_dir / "map_data.json").read_text())
            snapshot = json.loads((map_dir / "meta.json").read_text())
            images = {}
            for name in ("terrain.png", "id_map.png"):
                images[name] = base64.b64encode((map_dir / name).read_bytes()).decode()
            political = map_dir / "political.png"
            if political.exists():
                images["political.png"] = base64.b64encode(political.read_bytes()).decode()
            self._map_bundle = {
                "raw_map_data": raw_map,
                "snapshot": snapshot,
                "images": images,
            }
            skip = {"Ocean", "Lakes", "Unclaimed"}
            self.countries = [k for k in snapshot.get("nation_data", {}).keys()
                              if k not in skip][:20]
            if not self.countries:
                self.countries = [f"Country {i}" for i in range(1, 11)]
            print(f"[GD5] Loaded Europe map bundle ({len(self.countries)} countries)")
        except Exception as e:
            print(f"[GD5] Failed to load map bundle: {e}")

    def _heartbeat_loop(self):
        """Send periodic state broadcasts and pings to all clients."""
        while self.running:
            time.sleep(3.0)
            with self._lock:
                players_snapshot = {pid: p for pid, p in self.players.items() if p.get("conn")}
            for pid, p in players_snapshot.items():
                try:
                    send_frame(p["conn"], {
                        "version": PROTOCOL_VERSION,
                        "type": "ping",
                        "session_id": self.session_id,
                        "payload": {"nonce": secrets.token_hex(8)},
                    })
                except Exception as e:
                    print(f"[GD5] Heartbeat ping failed for {pid}: {e}")
            time.sleep(2.0)
            with self._lock:
                players_snapshot = {pid: p for pid, p in self.players.items() if p.get("conn")}
            for pid, p in players_snapshot.items():
                try:
                    send_frame(p["conn"], {
                        "version": PROTOCOL_VERSION,
                        "type": "state",
                        "session_id": self.session_id,
                        "payload": self.state_for_player(pid),
                    })
                except Exception as e:
                    print(f"[GD5] Heartbeat state failed for {pid}: {e}")

    def make_invite(self, fingerprint):
        invite_data = {
            "v": 1,
            "host": self.host,
            "port": self.port,
            "session": self.session_id,
            "fingerprint": fingerprint,
        }
        b64 = base64.urlsafe_b64encode(
            json.dumps(invite_data).encode()
        ).rstrip(b"=").decode()
        return f"gd5rt:{b64}"

    def state_for_player(self, player_id):
        state = {
            "phase": self.phase,
            "turn": self.turn,
            "max_turns": 30,
            "turn_minutes": 5,
            "players": [
                {"player_id": pid, "name": p["name"], "country_id": p["country_id"],
                 "ready": p["ready"], "submitted": False, "eliminated": False}
                for pid, p in self.players.items()
            ],
            "countries": self.countries,
        }
        if self.phase == "TURN" and self._map_bundle:
            state["game_state"] = self._map_bundle.get("snapshot", {})
        return state

    def handle_client(self, conn, addr):
        player_id = None
        try:
            print(f"[GD5] Client connected from {addr}")

            # Wait for join message.
            msg = recv_frame(conn)
            if not msg:
                print(f"[GD5] Empty first frame from {addr}")
                return
            print(f"[GD5] Received: {msg.get('type', '?')}")

            if msg.get("type") != "join":
                send_frame(conn, {
                    "version": PROTOCOL_VERSION,
                    "type": "error",
                    "request_id": msg.get("request_id", ""),
                    "payload": {"message": "Expected join"},
                })
                return

            # Accept the join.
            player_id = str(self.next_player_id)
            self.next_player_id += 1
            name = msg.get("payload", {}).get("name", f"Player {player_id}")
            # Auto-assign a country name from the list.
            auto_country = self.countries[(int(player_id) - 1) % len(self.countries)]
            with self._lock:
                self.players[player_id] = {
                    "name": name,
                    "country_id": auto_country,
                    "ready": False,
                    "conn": conn,
                }
            print(f"[GD5] Player {player_id} ({name}) joined")

            # Auto-start when second player joins (delayed)
            with self._lock:
                n_players = len(self.players)
            if n_players >= 2 and self.phase == "LOBBY":
                def _delayed_start():
                    time.sleep(5)
                    print("[GD5] Auto-starting game after delay...")
                    for p in self.players.values():
                        p["ready"] = True
                    if self._map_bundle:
                        snap = self._map_bundle.get("snapshot", {})
                        snap["active_players"] = [
                            p["country_id"] for p in self.players.values()
                        ]
                        snap["current_player_index"] = 0
                        first = next(iter(self.players.values()))
                        snap["player_country"] = first["country_id"]
                        self._broadcast_map_bundle()
                        time.sleep(1)
                    self.phase = "TURN"
                    self.turn = 1
                    self.broadcast_state()
                    print("[GD5] Game started, phase=TURN")
                threading.Thread(target=_delayed_start, daemon=True).start()

            # Broadcast state update to existing players.
            for pid, p in self.players.items():
                if pid != player_id and p.get("conn"):
                    try:
                        send_frame(p["conn"], {
                            "version": PROTOCOL_VERSION,
                            "type": "state",
                            "payload": self.state_for_player(pid),
                        })
                    except Exception:
                        pass

            send_frame(conn, {
                "version": PROTOCOL_VERSION,
                "type": "ok",
                "session_id": self.session_id,
                "request_id": msg.get("request_id", ""),
                "payload": {
                    "player_id": player_id,
                    "display_name": name,
                    "country_id": self.players[player_id]["country_id"],
                    "reconnect_token": secrets.token_urlsafe(32),
                    "state": self.state_for_player(player_id),
                },
            })

            # If game already started, send map bundle to the joiner.
            if self.phase != "LOBBY" and self._map_bundle:
                try:
                    send_frame(conn, {
                        "version": PROTOCOL_VERSION,
                        "type": "map_bundle",
                        "session_id": self.session_id,
                        "payload": {"map_bundle": self._map_bundle},
                    })
                    print(f"[GD5]   Sent map bundle to late joiner {player_id}")
                except Exception as e:
                    print(f"[GD5]   Failed to send map bundle to late joiner: {e}")

            # Message loop.
            while self.running:
                msg = recv_frame(conn)
                if not msg:
                    break
                msg_type = msg.get("type", "")
                req_id = msg.get("request_id", "")
                payload = msg.get("payload", {})
                print(f"[GD5] Player {player_id}: {msg_type}")

                if msg_type == "select_country":
                    cid = payload.get("country_id", 0)
                    self.players[player_id]["country_id"] = cid
                    send_frame(conn, {
                        "version": PROTOCOL_VERSION,
                        "type": "ok",
                        "request_id": req_id,
                        "payload": {"state": self.state_for_player(player_id)},
                    })
                    self.broadcast_state()

                elif msg_type == "ready":
                    self.players[player_id]["ready"] = payload.get("ready", True)
                    send_frame(conn, {
                        "version": PROTOCOL_VERSION,
                        "type": "ok",
                        "request_id": req_id,
                        "payload": {"state": self.state_for_player(player_id)},
                    })
                    self.broadcast_state()
                    # Auto-start when all players are ready
                    with self._lock:
                        all_ready = (len(self.players) >= 2 and
                                     all(p["ready"] for p in self.players.values()))
                    if all_ready and self.phase == "LOBBY":
                        print("[GD5] All players ready — starting game")
                        if self._map_bundle:
                            snap = self._map_bundle.get("snapshot", {})
                            snap["active_players"] = [
                                p["country_id"] for p in self.players.values()
                            ]
                            snap["current_player_index"] = 0
                            if self.players:
                                first = next(iter(self.players.values()))
                                snap["player_country"] = first["country_id"]
                            self._broadcast_map_bundle()
                            time.sleep(0.5)
                        self.phase = "TURN"
                        self.turn = 1
                        self.broadcast_state()

                elif msg_type == "sync_draft":
                    print(f"[GD5]   Draft for turn {payload.get('turn')}: "
                          f"{len(payload.get('commands', []))} commands")
                    send_frame(conn, {
                        "version": PROTOCOL_VERSION,
                        "type": "ok",
                        "request_id": req_id,
                        "payload": {"state": self.state_for_player(player_id)},
                    })

                elif msg_type == "submit":
                    orders = payload.get("orders", [])
                    print(f"[GD5]   Submit: {len(orders)} orders")
                    for i, o in enumerate(orders):
                        print(f"[GD5]     order[{i}]: {json.dumps(o)}")
                    self.last_orders = orders
                    send_frame(conn, {
                        "version": PROTOCOL_VERSION,
                        "type": "ok",
                        "request_id": req_id,
                        "payload": {"state": self.state_for_player(player_id)},
                    })
                    # Echo a state_update with province data so the bridge
                    # can translate it back to OD.
                    if orders:
                        send_frame(conn, {
                            "version": PROTOCOL_VERSION,
                            "type": "state_update",
                            "payload": {
                                "turn": self.turn,
                                "provinces": [
                                    {"id": 10, "owner": "FRA",
                                     "population": 500000,
                                     "development": 8, "fortification": 12,
                                     "economy": 15.5},
                                    {"id": 20, "owner": "DEU",
                                     "population": 300000,
                                     "development": 6, "fortification": 4,
                                     "economy": 10.0},
                                ],
                            },
                        })

                elif msg_type == "ready":
                    print(f"[GD5]   Ready (turn {payload.get('turn', '?')})")
                    self.turn += 1
                    # Send state_update with updated province data.
                    send_frame(conn, {
                        "version": PROTOCOL_VERSION,
                        "type": "state_update",
                        "payload": {
                            "turn": self.turn,
                            "provinces": [
                                {"id": 10, "owner": "FRA",
                                 "population": 500000 + self.turn * 1000,
                                 "development": 8, "fortification": 12,
                                 "economy": 15.5 + self.turn * 0.5},
                                {"id": 20, "owner": "DEU",
                                 "population": 300000 + self.turn * 500,
                                 "development": 6, "fortification": 4,
                                 "economy": 10.0 + self.turn * 0.3},
                            ],
                        },
                    })
                    print(f"[GD5]   -> state_update turn={self.turn}")

                elif msg_type == "ping":
                    send_frame(conn, {
                        "version": PROTOCOL_VERSION,
                        "type": "pong",
                        "payload": {},
                    })

                elif msg_type == "pong":
                    pass  # ignore

                elif msg_type == "chat":
                    text = payload.get("text", "")
                    print(f"[GD5]   Chat: {text}")
                    # Broadcast to others.
                    for pid, p in self.players.items():
                        if pid != player_id and p.get("conn"):
                            try:
                                send_frame(p["conn"], {
                                    "version": PROTOCOL_VERSION,
                                    "type": "chat",
                                    "payload": {
                                        "player_id": player_id,
                                        "name": self.players[player_id]["name"],
                                        "text": text,
                                    },
                                })
                            except Exception:
                                pass

                else:
                    send_frame(conn, {
                        "version": PROTOCOL_VERSION,
                        "type": "error",
                        "request_id": req_id,
                        "payload": {"message": f"Unknown type: {msg_type}"},
                    })

        except Exception as e:
            print(f"[GD5] Error with {addr}: {e}")
        finally:
            if player_id and player_id in self.players:
                print(f"[GD5] Player {player_id} disconnected")
                del self.players[player_id]

    def broadcast_state(self):
        for pid, p in self.players.items():
            if p.get("conn"):
                try:
                    send_frame(p["conn"], {
                        "version": PROTOCOL_VERSION,
                        "type": "state",
                        "session_id": self.session_id,
                        "payload": self.state_for_player(pid),
                    })
                except Exception:
                    pass

    def _broadcast_map_bundle(self):
        if not self._map_bundle:
            return
        print("[GD5] Broadcasting map bundle to all players...")
        for pid, p in self.players.items():
            if p.get("conn"):
                try:
                    send_frame(p["conn"], {
                        "version": PROTOCOL_VERSION,
                        "type": "map_bundle",
                        "game_version": GAME_VERSION,
                        "session_id": self.session_id,
                        "payload": {"map_bundle": self._map_bundle},
                    })
                    print(f"[GD5]   Sent map bundle to player {pid}")
                except Exception as e:
                    print(f"[GD5]   Failed to send map bundle to {pid}: {e}")

    def run(self):
        tmpdir = tempfile.mkdtemp(prefix="gd5test_")
        cert_path = os.path.join(tmpdir, "cert.pem")
        key_path = os.path.join(tmpdir, "key.pem")
        der_bytes = generate_self_signed_cert(cert_path, key_path)
        fp = cert_fingerprint(der_bytes)

        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.minimum_version = ssl.TLSVersion.TLSv1_2
        ctx.load_cert_chain(cert_path, key_path)

        sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        sock.bind((self.host, self.port))
        sock.listen(8)
        self.running = True
        threading.Thread(target=self._heartbeat_loop, daemon=True).start()

        invite = self.make_invite(fp)
        print(f"[GD5] Test server listening on {self.host}:{self.port}")
        print(f"[GD5] Session: {self.session_id}")
        print(f"[GD5] Fingerprint: {fp}")
        print(f"[GD5] Invite: {invite}")
        print(f"[GD5] Waiting for connections...")

        try:
            while self.running:
                sock.settimeout(1.0)
                try:
                    client_sock, addr = sock.accept()
                except socket.timeout:
                    continue
                tls_conn = ctx.wrap_socket(client_sock, server_side=True)
                t = threading.Thread(target=self.handle_client,
                                     args=(tls_conn, addr), daemon=True)
                t.start()
        except KeyboardInterrupt:
            print("\n[GD5] Shutting down")
        finally:
            self.running = False
            sock.close()


def main():
    parser = argparse.ArgumentParser(description="GD5 test server for Mygrant")
    parser.add_argument("--port", type=int, default=DEFAULT_PORT)
    parser.add_argument("--host", default="127.0.0.1")
    args = parser.parse_args()

    server = Gd5TestServer(host=args.host, port=args.port)
    server.run()


if __name__ == "__main__":
    main()
