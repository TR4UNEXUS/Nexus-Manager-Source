#!/usr/bin/env python3
"""Exercise the installer's real queues and USB readiness with host threads."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
src = root / "sphaira/source"
yati = (src / "yati/yati.cpp").read_text()
client = (src / "nexus/nx_Client.cpp").read_text()
header = (root / "sphaira/include/nexus/nx_Client.hpp").read_text()


def between(text, start, stop):
    pos = text.index(start)
    return text[pos:text.index(stop, pos)]


fixture = (root / "tests/install_worker_fixture.cpp").read_text()
fixture = fixture.replace("// PRODUCTION_STATUS", between(header, "struct Status {", "struct Info {"))
fixture = fixture.replace("// PRODUCTION_READINESS",
    (root / "sphaira/include/nexus/usb_readiness.hpp").read_text().split("namespace nexus {", 1)[1].rsplit("}", 1)[0] +
    between(client, "Result Client::Check(", "Result Client::VirtualSdStatus("))
fixture = fixture.replace("// PRODUCTION_QUEUES",
    between(yati, "struct ThreadBuffer {", "struct UsbVerificationProgress {") +
    between(yati, "auto ThreadData::GetResults()", "Result ThreadData::Read("))
fixture = fixture.replace("// PRODUCTION_START",
    between(yati, "const auto start_next =", "    R_TRY(start_next(t_decompress))"))
with tempfile.TemporaryDirectory(prefix="nexus-workers-") as directory:
    path = Path(directory) / "workers.cpp"
    path.write_text(fixture)
    for opt in ("-O0", "-O2"):
        exe = path.with_suffix("")
        subprocess.run(["g++", "-std=c++20", "-pthread", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie",
                        opt, str(path), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=30)
