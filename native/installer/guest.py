# SPDX-License-Identifier: GPL-3.0-or-later
"""Use the same iDroid Actions archive as Honguo. Extract only phone files."""
import hashlib
import io
import json
from pathlib import Path
import struct
import subprocess
import sys
import tarfile
import zipfile

FILES = {
    "guest-installer/idroid-installd": "usr/libexec/idroid-installd",
    "guest-installer/idroid-status-bar.dylib": "usr/libexec/idroid-status-bar.dylib",
    "guest-dns/idroid-dns": "usr/libexec/idroid-dns",
    "guest-audio/iDroidAudio.driver/iDroidAudio": "Library/Audio/Plug-Ins/HAL/iDroidAudio.driver/iDroidAudio",
    "guest-audio/iDroidAudio.driver/Info.plist": "Library/Audio/Plug-Ins/HAL/iDroidAudio.driver/Info.plist",
}


GPU_BUNDLE = "System/Library/Extensions/reims-graphics.bundle/"
GPU_FILES = {"gpu/bundle/reims-graphics.bundle/" + suffix: GPU_BUNDLE + suffix
             for suffix in ("reims-graphics", "Info.plist", "_CodeSignature/CodeResources", "wire-version-3")}


def components(blob, graphics=False):
    wanted = {**FILES, **GPU_FILES} if graphics else FILES
    with zipfile.ZipFile(io.BytesIO(blob)) as z:
        if z.namelist() != ["ios.tar"] or z.getinfo("ios.tar").file_size > 128 << 20:
            raise ValueError("unexpected iDroid guest archive")
        bundle = z.read("ios.tar")
    result = {}
    with tarfile.open(fileobj=io.BytesIO(bundle), mode="r:") as tar:
        for item in tar:
            if item.name not in wanted:
                continue
            target = wanted[item.name]
            marker = target == GPU_BUNDLE + "wire-version-3"
            if (target in result or not item.isfile() or item.size > 32 << 20 or
                    (item.size == 0) != marker):
                raise ValueError("invalid component: " + item.name)
            with tar.extractfile(item) as stream:
                data = stream.read()
            if not marker and not target.endswith(("Info.plist", "_CodeSignature/CodeResources")):
                # Thin arm64e MH_DYLIB for the panel helper, MH_EXECUTE for services,
                # and MH_BUNDLE for the audio and graphics drivers.
                kind = 6 if target.endswith(".dylib") else 2 if target.startswith("usr/libexec/") else 8
                if len(data) < 32 or struct.unpack_from("<IIII", data) != (0xFEEDFACF, 0x0100000C, 0x80000002, kind):
                    raise ValueError("unexpected arm64e program: " + item.name)
            result[target] = data
    if set(result) != set(wanted.values()):
        raise ValueError("incomplete iOS guest components")
    return result


def main():
    lock_path, archive, dst = map(Path, sys.argv[1:4])
    meta = json.loads(lock_path.read_text(encoding="utf-8"))
    if meta["commit"] != lock_path.with_name("upstream.lock").read_text().strip():
        raise ValueError("guest artifact and kernel must match")
    expected = meta["sha256"]
    graphics = sys.argv[-1] == "--graphics"
    args = sys.argv[:-1] if graphics else sys.argv
    if len(args) == 6:
        # An explicit hash of a developer's local Xcode build. Never
        # substitute this digest for the upstream artifact or vice versa.
        if archive.name != "guest-local.zip" or not archive.is_file():
            raise ValueError("expected a local Xcode archive at out/tools/guest-local.zip")
        expected = sys.argv[5].lower()
    if archive.exists():
        if archive.stat().st_size > 128 << 20:
            raise ValueError("oversized guest archive")
        blob = archive.read_bytes()
    else:
        gh = sys.argv[4]
        api = "repos/tiann/iDroid/actions/artifacts/" + str(int(meta["artifact"]))
        info = json.loads(subprocess.check_output([gh, "api", api]))
        if info["expired"] or info["workflow_run"]["head_sha"] != meta["commit"] or info["name"] != "ios":
            raise ValueError("unavailable or incompatible guest asset")
        blob = subprocess.check_output([gh, "api", api + "/zip"])
    if hashlib.sha256(blob).hexdigest() != expected:
        raise ValueError("iDroid guest SHA-256 mismatch")
    selected = components(blob, graphics)
    if not archive.exists():
        archive.write_bytes(blob)
    for name, data in selected.items():
        out = dst / name
        out.parent.mkdir(parents=True, exist_ok=True)
        if not out.exists() or out.read_bytes() != data:
            out.write_bytes(data)


if __name__ == "__main__":
    main()
