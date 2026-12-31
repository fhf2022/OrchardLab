# SPDX-License-Identifier: GPL-3.0-or-later
"""Keep just the verified Wire library and build headers between phone iterations."""
import hashlib
import json
import os
import runpy
from pathlib import Path
import sys

BASE = Path(__file__).resolve().parents[1]
STORE = BASE / "out/gpu"
PORT = BASE / "out/native-src/honguo/app/ports/idroid"
UP = BASE / "out/native-src/idroid"
LIB = STORE / "libreims_vgpu.so"
INCLUDE = STORE / "include"
RECORD = STORE / "runtime.json"
HEADERS = ("crates/reims-vgpu-graphics/include", "crates/reims-vgpu-c/include", "guest/kext/src")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def inputs(sdk):
    files = [BASE / "scripts" / name for name in ("prepare-gpu.py", "gpu-rust.py", "gpu-clang.rs",
                                                  "build-gpu.ps1", "gpu-cache.py")]
    files += [UP / "gpu/sources.lock", PORT / "upstream.lock", PORT / "gpu/trees.json", PORT / "gpu/spirv.rs"]
    patches = runpy.run_path(str(BASE / "scripts/prepare-gpu.py"))["PHONE"]
    files.extend(BASE / "patches" / patch for patch, _ in patches.values())
    for folder in (UP, PORT):
        for name in ("reims-vgpu", "metal2vulkan"):
            files.extend(sorted(p for p in (folder / "gpu/patches" / name).iterdir() if p.is_file()))
    source = {str(p.relative_to(BASE)): digest(p) for p in files}
    source["sdk"] = digest(sdk / "oh-uni-package.json")
    return hashlib.sha256(json.dumps(source, sort_keys=True).encode("utf8")).hexdigest()


def main():
    action, sdk = sys.argv[1:]
    key = inputs(Path(sdk))
    if action == "check":
        if RECORD.is_file() and LIB.is_file():
            data = json.loads(RECORD.read_text())
            if data.get("key") == key and data.get("library") == digest(LIB) and data.get("headers"):
                actual = {p.name: digest(p) for p in INCLUDE.iterdir() if p.is_file()} if INCLUDE.is_dir() else {}
                if actual == data["headers"]:
                    return 0
        return 3
    if action != "write":
        raise ValueError("expected check or write")
    INCLUDE.mkdir(exist_ok=True)
    headers = {}
    for sub in HEADERS:
        for src in (STORE / "reims-vgpu" / sub).iterdir():
            if not src.is_file() or src.suffix not in (".h", ".hpp"):
                continue
            if src.name in headers:
                raise ValueError("duplicate header: " + src.name)
            headers[src.name] = digest(src)
            dst = INCLUDE / src.name
            if not dst.is_file() or digest(dst) != headers[src.name]:
                dst.write_bytes(src.read_bytes())
    if not {"reims_graphics_wire.h","reims_vgpu.h","RgfxFeatures.hpp"}.issubset(headers):
        raise ValueError("incomplete Wire headers")
    data = {"key": key, "library": digest(LIB), "headers": headers}
    tmp = RECORD.with_suffix(".tmp")
    tmp.write_text(json.dumps(data, sort_keys=True))
    os.replace(tmp, RECORD)
    return 0


if __name__ == "__main__":
    sys.exit(main())
