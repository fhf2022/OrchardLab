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
    "guest-dns/idroid-dns": "usr/libexec/idroid-dns",
    "guest-audio/iDroidAudio.driver/iDroidAudio": "Library/Audio/Plug-Ins/HAL/iDroidAudio.driver/iDroidAudio",
    "guest-audio/iDroidAudio.driver/Info.plist": "Library/Audio/Plug-Ins/HAL/iDroidAudio.driver/Info.plist",
}


def components(blob):
    with zipfile.ZipFile(io.BytesIO(blob)) as z:
        if z.namelist() != ["ios.tar"] or z.getinfo("ios.tar").file_size > 128 << 20:
            raise ValueError("unexpected iDroid guest archive")
        bundle = z.read("ios.tar")
    result = {}
    with tarfile.open(fileobj=io.BytesIO(bundle), mode="r:") as tar:
        for item in tar:
            if item.name not in FILES:
                continue
            target = FILES[item.name]
            if target in result or not item.isfile() or not 0 < item.size <= 32 << 20:
                raise ValueError("invalid component: " + item.name)
            with tar.extractfile(item) as stream:
                data = stream.read()
            if target.startswith("usr/libexec/"):
                # Thin little-endian arm64e MH_EXECUTE from the pinned iOS workflow.
                if len(data) < 32 or struct.unpack_from("<IIII", data) != (0xFEEDFACF, 0x0100000C, 0x80000002, 2):
                    raise ValueError("expected a phone arm64e executable: " + item.name)
            result[target] = data
    if set(result) != set(FILES.values()):
        raise ValueError("incomplete iOS guest components")
    return result


def main():
    lock_path, archive, dst = map(Path, sys.argv[1:4])
    meta = json.loads(lock_path.read_text(encoding="utf-8"))
    if meta["commit"] != lock_path.with_name("upstream.lock").read_text().strip():
        raise ValueError("guest artifact and kernel must match")
    if archive.exists():
        blob = archive.read_bytes()
    else:
        gh = sys.argv[4]
        api = "repos/tiann/iDroid/actions/artifacts/" + str(int(meta["artifact"]))
        info = json.loads(subprocess.check_output([gh, "api", api]))
        if info["expired"] or info["workflow_run"]["head_sha"] != meta["commit"] or info["name"] != "ios":
            raise ValueError("unavailable or incompatible guest asset")
        blob = subprocess.check_output([gh, "api", api + "/zip"])
    if hashlib.sha256(blob).hexdigest() != meta["sha256"]:
        raise ValueError("iDroid guest SHA-256 mismatch")
    selected = components(blob)
    if not archive.exists():
        archive.write_bytes(blob)
    for name, data in selected.items():
        out = dst / name
        out.parent.mkdir(parents=True, exist_ok=True)
        if not out.exists() or out.read_bytes() != data:
            out.write_bytes(data)


if __name__ == "__main__":
    main()
