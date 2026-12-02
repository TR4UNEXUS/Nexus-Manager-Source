"""Exercise the production pairing worker with real sockets and TLS, and a temporary SD.

Linux dependencies: g++, libmbedtls-dev 2.28, Python 3. Run while UDP/TCP
48732 is free on loopback. Only platform lifecycle and storage I/O are stubbed.
"""
import hashlib
import os
from pathlib import Path
import re
import secrets
import socket
import ssl
import subprocess
import tempfile
import time

root = Path(__file__).resolve().parents[1]
# The outer MainMenu owns the Nexus menu and is the widget on the app stack.
app_loop = (root / "sphaira/source/app.cpp").read_text().split("void App::Update() {", 1)[1].split("void App::Draw()", 1)[0]
assert "nexus::wifi::Poll()" in app_loop and "nexus::wifi::WantsLibrary()" in app_loop
assert "accepts_paired_connection=true" in (root / "sphaira/source/ui/menus/main_menu.cpp").read_text()
shim = root / "tests/paired_wifi_host"
address = ("127.0.0.1", 48732)
context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
context.check_hostname = False
context.verify_mode = ssl.CERT_NONE  # The application pins the exact leaf below.


def discover():
    nonce = secrets.token_hex(16)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
        udp.settimeout(1)
        udp.sendto(("NXDISC1 " + nonce).encode(), address)
        reply, peer = udp.recvfrom(200)
    prefix, echo, fingerprint = reply.decode().split()
    assert peer == address and prefix == "NXSW1" and echo == nonce
    assert re.fullmatch("[0-9a-f]{64}", fingerprint)
    return fingerprint


def request(pin, key, verb, arg="-", path=""):
    with socket.create_connection(address, timeout=3) as sock, context.wrap_socket(sock) as tls:
        assert hashlib.sha256(tls.getpeercert(binary_form=True)).hexdigest() == pin
        tls.sendall(f"{verb}\t{key}\t{arg}\t0\t{path}\n".encode())
        with tls.makefile("rb") as f:
            result = f.readline().strip()
            if result.startswith(b"DATA "):
                return f.read(int(result[5:]))
            return result


with tempfile.TemporaryDirectory() as directory:
    fixture = Path(directory) / "wifi-test"
    subprocess.run(["g++", "-std=c++20", "-O1", "-pthread", "-I"+str(shim),
                    "-I"+str(root/"sphaira/include"), str(root/"sphaira/source/nexus/wifi_link.cpp"),
                    str(shim/"fixture.cpp"), "-lmbedtls", "-lmbedx509", "-lmbedcrypto", "-o", str(fixture)], check=True)
    token = secrets.token_hex(32)
    pinned = None
    for first in (True, False):
        proc = subprocess.Popen([fixture, directory], env={**os.environ, "NX_FIXTURE_IP":address[0], **({"NX_FIXTURE_SHORT_MEMORY":"1"} if first else {})},
                                stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        try:
            prompt = proc.stdout.readline()
            for _ in range(20):
                try:
                    fingerprint = discover()
                    break
                except (TimeoutError, OSError):
                    time.sleep(.05)
            else:
                raise AssertionError("No discovery response")
            for verb in ("HELLO", "REMOVEGAME", "REMOVESTATUS", "GAMESDCARD", "GAMEUSERCARD"):
                assert request(fingerprint, secrets.token_hex(32), verb) == b"DENIED"
            if first:
                code = re.search(r"Pairing code (\d{6})", prompt)[1]
                assert request(fingerprint, token, "PAIR", str((int(code)+1)%1000000).zfill(6)) == b"DENIED"
                assert request(fingerprint, token, "PAIR", code) == b"OK"
                pinned = fingerprint
            assert fingerprint == pinned
            if first:
                proc.stdin.write("updater-open\n")
                proc.stdin.flush()
                assert proc.stdout.readline().strip()=="opened socket device"
            for _ in range(30):
                if request(pinned, token, "HELLO")==b"OK":
                    break
                time.sleep(.05)
            assert request(pinned, token, "HELLO", "queue1")==b"OK QUEUE1"
            assert request(pinned, token, "GAME", "queue1/8/2/-")==b"ERR"
            # Finish the updater while an authenticated upload owns an accepted socket.
            with socket.create_connection(address, timeout=4) as sock, context.wrap_socket(sock) as tls, tls.makefile("rb") as incoming:
                assert hashlib.sha256(tls.getpeercert(binary_form=True)).hexdigest()==pinned
                queue_arg = "queue1/2/50/-" if first else "-"
                tls.sendall(f"GAME\t{token}\t{queue_arg}\t8192\tsample.nsp\n".encode())
                assert incoming.readline()==b"READY\n"
                tls.sendall(b"N"*4096)
                for _ in range(40):
                    proc.stdin.write("progress\n")
                    proc.stdin.flush()
                    name, count, amount = proc.stdout.readline().rstrip("\n").split(" ")
                    if int(amount.split("/")[0]):
                        break
                    time.sleep(.025)
                assert name=="sample.nsp" and count==("2/50" if first else "")
                current,total=map(int,amount.split("/"))
                assert 0<current<=4096 and total==8192
                proc.stdin.write("updater-finished\n")
                proc.stdin.flush()
                assert proc.stdout.readline().strip()=="released socket device"
                tls.sendall(b"N"*4096)
                assert incoming.readline()==b"OK\n"
            # Repeat the teardown while the idle listener is polling its two sockets.
            proc.stdin.write("updater-open\nupdater-finished\n")
            proc.stdin.flush()
            assert proc.stdout.readline().strip()=="opened socket device"
            assert proc.stdout.readline().strip()=="released socket device"
            assert discover()==pinned
            for _ in range(30):
                if request(pinned, token, "HELLO") == b"OK":
                    break
                time.sleep(.05)
            assert request(pinned, token, "LIB", path="library.tsv").startswith(b"NXREMOTE1\t")
            assert request(pinned, token, "DELETE", path="/") == b"ERR"
            if not first:
                proc.stdin.write("poll-error\n")
                proc.stdin.flush()
                assert proc.stdout.readline().strip()=="listener released"
                for _ in range(16):
                    try:
                        assert discover()==pinned
                        break
                    except TimeoutError:
                        pass
                else:
                    raise AssertionError("Wi-Fi listener did not recover")
                assert request(pinned, token, "LIB", path="library.tsv").startswith(b"NXREMOTE1\t")
            proc.stdin.write("updater-open\n")
            proc.stdin.flush()
            assert proc.stdout.readline().strip()=="opened socket device"
        finally:
            proc.communicate("exit\n", timeout=6)
            assert proc.returncode==0
print("PASS pairing, cold-start reconnect, updater socket teardown, low-memory fallback, listener recovery and balanced shutdown.")

