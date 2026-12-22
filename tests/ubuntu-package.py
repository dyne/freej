#!/usr/bin/env python3
"""Audit a native runtime package without installing it or loading its libraries."""

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


def output(*argv):
    return subprocess.check_output(argv, text=True)


def require(condition, diagnostic):
    if not condition:
        raise RuntimeError(diagnostic)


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
        # All seven compiled SPIR-V modules must be present in the installed library.
        data = (libraries / "libfreej.so.2").read_bytes()
        source = Path(__file__).resolve().parents[1] / "src/gpu/shaders"
        for shader in source.glob("*.spv"):
            require(shader.read_bytes() in data, f"missing embedded shader: {shader.name}")
        require(len(list(source.glob("*.spv"))) == 7, "expected seven source shaders")
    print(f"Package audit passed: {distribution} {arch}; system dependencies, seven shaders, relocatable ELF.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path)
    parser.add_argument("--arch", choices=("amd64", "arm64"), required=True)
    parser.add_argument("--distribution", choices=("ubuntu-24.04", "debian-13"), default="ubuntu-24.04")
    parser.add_argument("--forbid-prefix", action="append", default=[])
    arguments = parser.parse_args()
    audit(arguments.package.resolve(), arguments.arch, arguments.distribution, arguments.forbid_prefix)
