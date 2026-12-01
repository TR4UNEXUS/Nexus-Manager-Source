from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root / "sphaira/source/nexus/paired_cleanup.cpp").read_text()
implementation = source[source.index("namespace nexus::pairedcleanup {"):]
fixture = (root / "tests/paired_cleanup_fixture.cpp").read_text().replace("// PRODUCTION", implementation)
with tempfile.TemporaryDirectory(prefix="nexus-paired-cleanup-") as temp:
    scratch = Path(temp)
    cpp = scratch / "test.cpp"
    cpp.write_text(fixture)
    binary = scratch / "test"
    subprocess.run(["g++", "-std=c++20", "-O2", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-no-pie", "-I", str(root/"sphaira/include"),
                    str(cpp), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True, timeout=30)


    inventory = (root / "sphaira/source/nexus/game_cleanup.cpp").read_text()
    start = inventory.index("Result ScanUnlinkedContent(")
    end = inventory.index("Result ScanCleanup(", start)
    orphan = (root / "tests/orphan_fixture.cpp").read_text()
    cpp.write_text(orphan.replace("// SCAN_PRODUCTION", inventory[start:end]))
    subprocess.run(["g++", "-std=c++20", "-O2", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-no-pie", "-I", str(root/"sphaira/include"),
                    str(cpp), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True, timeout=30)
