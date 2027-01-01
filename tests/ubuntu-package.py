#!/usr/bin/env python3
"""Audit a native runtime package without installing it or loading its libraries."""

import argparse
import importlib.util
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True


def output(*argv):
    return subprocess.check_output(argv, text=True)


def require(condition, diagnostic):
    if not condition:
        raise RuntimeError(diagnostic)


def embedded_shaders(library, executable, source):
    tool = Path(__file__).resolve().parents[1] / "tools/gpu/nv12_shader.py"
    spec = importlib.util.spec_from_file_location("package_shader_tools", tool)
    shaders = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(shaders)
    manifest = json.loads((source / "manifest.json").read_text())
    require(type(manifest.get("schema")) is int and manifest["schema"] == 1 and
            isinstance(manifest.get("shaders"), list) and manifest["shaders"], "shader manifest schema/empty set")
    shaders.base.verify(source)  # Exact declared modules, metadata and source/artifact hashes.
    expected = {entry["source"] + ".spv" for entry in manifest["shaders"]}
    require({path.name for path in source.glob("*.spv")} == expected, "shader artifact set differs from manifest")
    for name in sorted(expected):
        require((source / name).read_bytes() in library, f"missing embedded shader: {name}")
    # NV12 is linked into the release CLI separately from the compositor registry.
    nv12 = source.parent
    artifact = (nv12 / "nv12.frag.spv").read_bytes()
    include = (nv12 / "nv12_shader.h").read_bytes()
    lock = json.loads((nv12 / "nv12-shader.json").read_text())
    require(lock == dict(source=shaders.digest((nv12 / "nv12.frag").read_bytes()),
                        artifact=shaders.digest(artifact), header=shaders.digest(include),
                        compiler=shaders.base.COMPILER, validator=shaders.base.VALIDATOR,
                        flags=shaders.base.FLAGS), "NV12 shader lock mismatch")
    shaders.base.validate_stage(artifact, "fragment")
    require(include == shaders.header(artifact), "NV12 embedded bytes mismatch")
    require(artifact in executable, "missing embedded shader: nv12.frag.spv (CLI)")
    encode = shaders.check_asset(nv12, "rgb_to_nv12", ".comp", "compute")
    require(encode in executable, "missing embedded shader: rgb_to_nv12.comp.spv (CLI)")
    return len(expected)


def audit(package, arch, distribution, forbidden=()):
    runtime = {"ubuntu-24.04": "libmozjs-115-0t64", "debian-13": "libmozjs-128-0"}[distribution]
    fields = output("dpkg-deb", "-f", str(package), "Package", "Architecture", "Depends")
    require(re.search(r"^Package: freej$", fields, re.M), fields)
    require(re.search(rf"^Architecture: {arch}$", fields, re.M), fields)
    depends = fields.split("Depends: ", 1)[1]
    require(re.search(rf"\b{runtime}\b", depends), depends)
    require(all(re.search(rf"\b{name}", depends) for name in
                ("ffmpeg", "libavcodec", "libavformat", "libavfilter", "libfftw3")), depends)
    require(not re.search(r"(?i)vulkan|libsdl|glslang|spirv", depends), depends)
    with tempfile.TemporaryDirectory(prefix="freej-package-audit-") as directory:
        root = Path(directory)
        subprocess.run(["dpkg-deb", "-x", str(package), directory], check=True)
        libraries = root / "usr/lib/freej"
        require(not list(root.rglob("*SDL*.so*")), "private shared SDL")
        require(not list(root.rglob("*mozjs*.so*")), "private SpiderMonkey")
        require(not list(root.rglob("*.spv")), "runtime shader files")
        for path, rpath in ((root / "usr/bin/freej", "$ORIGIN/../lib/freej"),
                            (libraries / "libfreej.so.2", "$ORIGIN")):
            header = output("readelf", "-h", str(path))
            machine = {"amd64": "Advanced Micro Devices X86-64", "arm64": "AArch64"}[arch]
            require(re.search(rf"Machine:\s+{machine}\s*$", header, re.M), header)
            dynamic = output("readelf", "-d", str(path))
            search = re.findall(r"\((?:RUNPATH|RPATH)\).*?\[(.*?)\]", dynamic)
            require(search == [rpath], (str(path), search))
            needed = re.findall(r"\(NEEDED\).*?\[(.*?)\]", dynamic)
            require(not any("/" in name or re.search(r"(?i)SDL|vulkan|glslang|spirv", name)
                            for name in needed), needed)
            for prefix in (*forbidden, str(Path(__file__).resolve().parents[1])):
                require(prefix.encode() not in path.read_bytes(), f"checkout/build path: {prefix}")
        source = Path(__file__).resolve().parents[1] / "src/gpu/shaders"
        count = embedded_shaders((libraries / "libfreej.so.2").read_bytes(),
                                 (root / "usr/bin/freej").read_bytes(), source)
    print(f"Package audit passed: {distribution} {arch}; system dependencies, {count} compositor shaders + two NV12 CLI shaders, relocatable ELF.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path)
    parser.add_argument("--arch", choices=("amd64", "arm64"), required=True)
    parser.add_argument("--distribution", choices=("ubuntu-24.04", "debian-13"), default="ubuntu-24.04")
    parser.add_argument("--forbid-prefix", action="append", default=[])
    arguments = parser.parse_args()
    audit(arguments.package.resolve(), arguments.arch, arguments.distribution, arguments.forbid_prefix)
