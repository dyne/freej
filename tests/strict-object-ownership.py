#!/usr/bin/env python3
"""Check every Ninja whole-archive consumer and partially link CPU graph users."""
import json
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

build = Path(sys.argv[1]).resolve()
linker = sys.argv[2]
rules = {}
for line in (build / "build.ninja").read_text().splitlines():
    if line.startswith("build "):
        outputs, rest = line[6:].split(": ", 1)
        words = shlex.split(rest)
        direct = words[1:words.index("|")] if "|" in words else words[1:]
        if "||" in direct:
            direct = direct[:direct.index("||")]
        rule = dict(kind=words[0], inputs=direct, properties={})
        for output in shlex.split(outputs):
            rules[output] = rule
    elif line.startswith("  ") and " = " in line:
        key, value = line.strip().split(" = ", 1)
        rule["properties"][key] = value

def objects(rule):
    return [p for p in rule["inputs"] if p.endswith(".o")]

def source(obj):
    return str(Path(rules[obj]["inputs"][0]).resolve())

archive = objects(rules["src/libfreej.a"])
owners = {source(obj): obj for obj in archive}
if len(owners) != len(archive):
    raise RuntimeError("libfreej.a contains duplicate source ownership")
consumers = {}
duplicates = {}
for name, rule in rules.items():
    if "EXECUTABLE_LINKER" not in rule["kind"]:
        continue
    libraries = rule["properties"].get("LINK_LIBRARIES", "")
    if "src/libfreej.a" not in libraries:
        continue
    if "--whole-archive" not in libraries:
        raise RuntimeError(f"{name} lost strict whole-archive linkage")
    direct = objects(rule)
    consumers[name] = direct
    overlap = [{"direct": obj, "archived": owners[source(obj)]}
               for obj in direct if source(obj) in owners]
    if overlap:
        duplicates[name] = overlap
print(json.dumps(dict(wholeArchiveConsumers=len(consumers), duplicates=duplicates), indent=2), flush=True)
if duplicates:
    raise RuntimeError("whole-archive consumers duplicate engine implementation objects")

affected = ["src/freej", "tests/transition-scalar-driver", "tests/color-scalar-driver",
            "tests/spatial-scalar-driver", "tests/fusion-scalar-driver", "tests/gpu-snapshot-driver"]
cpu = [obj for obj in archive if "/freej_transition.dir/" in obj or "/freej_picture_sources.dir/" in obj]
if len(cpu) != 6:
    raise RuntimeError(f"expected six CPU graph implementation objects, got {cpu}")
with tempfile.TemporaryDirectory(prefix="strict-object-ownership-", dir=build) as work:
    for i, name in enumerate(affected):
        direct = consumers[name]
        inputs = [build / obj for obj in cpu + direct]
        if not all(p.is_file() for p in inputs):
            raise RuntimeError(f"build {name} and CPU graph objects before this test")
        subprocess.run([linker, "-r", "-o", str(Path(work) / f"{i}.o"), *map(str, inputs)], check=True)
        print(f"partial link passed: {name}, {len(inputs)} actual objects")
print(f"PASS {len(consumers)} whole-archive consumers; six actual CPU graph partial links")
