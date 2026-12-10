"""Check the standalone SDK source and public-consumer build boundary."""
import json
from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[1]
if len(sys.argv) != 2:
    raise SystemExit("usage: check_boundaries.py BUILD/compile_commands.json")
for excluded in ("apps", "platform"):
    if (root / excluded).exists():
        raise SystemExit(f"Standalone SDK must not contain {excluded}/")

units = json.loads(Path(sys.argv[1]).read_text())
core_units = 0
for unit in units:
    file = Path(unit["file"]).resolve()
    if not any(file.is_relative_to(root / directory)
               for directory in ("core", "third_party", "tests", "benchmarks")):
        raise SystemExit(f"Unexpected source in SDK build: {file}")
    command = unit.get("command", " ".join(unit.get("arguments", [])))
    if "CMakeFiles/proximitylink.dir" in command:
        core_units += 1
        if not file.is_relative_to(root / "core"):
            raise SystemExit(f"Non-core source linked into SDK: {file}")
if not core_units:
    raise SystemExit("No SDK compilation units found; wrong compile database?")

private_names = {p.name for p in (root / "core").rglob("*")
                 if p.suffix in (".h", ".hpp")}
for directory in ("include", "examples"):
    for file in (root / directory).rglob("*"):
        if file.suffix not in (".c", ".cpp", ".h", ".hpp"):
            continue
        for include in re.findall(r'^\s*#\s*include\s*["<]([^">]+)', file.read_text(), re.M):
            target = (file.parent / include).resolve()
            if (Path(include).name in private_names or
                any(target.is_relative_to(root / private)
                    for private in ("core", "third_party", "apps", "platform"))):
                raise SystemExit(f"Private include in {file}: {include}")
print(f"SDK boundary passed: {core_units} core compilation units; public examples independent")
