"""Run production paired browser and mod commands against isolated SD and USB trees."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = root / "sphaira/source/nexus"
headers = root / "sphaira/include/nexus"
native = (source / "file_manager.cpp").read_text()
types = (headers / "file_manager.hpp").read_text()
mods = (source / "mod_contents.cpp").read_text()
mod_types = (headers / "mod_contents.hpp").read_text()
start = native.index("namespace {\nstd::vector<std::string> Fields")
with tempfile.TemporaryDirectory(prefix="nexus-storage-") as directory:
    tmp = Path(directory)
    sections = {
        "file_structs": types[types.index("struct Selection"):types.index("Result VolumeGeneration")],
        "file_ops": native[native.index("Result PrepareTransfer("):start],
        "browser": native[start:native.rfind("}")],
        "mod_types": mod_types[mod_types.index("namespace sphaira::modcontents"):],
        "mod_ops": mods[mods.index("namespace sphaira::modcontents"):],
    }
    for name, code in sections.items():
        (tmp / (name + ".inc")).write_text(code)
    binary = tmp / "test"
    subprocess.run(["g++", "-std=c++20", "-O1", "-fsanitize=address,undefined", "-no-pie",
                    "-I", str(tmp), "-I", str(headers.parent),
                    str(root / "tests/paired_storage_fixture.cpp"), "-lcrypto", "-o", str(binary)], check=True)
    subprocess.run([str(binary)], cwd=tmp, check=True, timeout=30)

