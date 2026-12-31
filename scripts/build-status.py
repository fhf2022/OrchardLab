# SPDX-License-Identifier: GPL-3.0-or-later
"""Build OrchardLab's own iOS status client for the directory-backed guest."""
import hashlib
import io
import os
from pathlib import Path
import plistlib
import struct
import subprocess
import sys
import tempfile
import urllib.request
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "out"
RELEASE = ("https://github.com/indygreg/apple-platform-rs/releases/download/"
           "apple-codesign%2F0.29.0/apple-codesign-0.29.0-x86_64-pc-windows-msvc.zip")
ZIP_SHA = "54bb500e2da7a8de02fcae0f331d1cac6e6d7173b4281042ff9c528ba3159aaa"
EXE_SHA = "4763d9e8a66a01a5cff91ad77071ec8a7032f2ebd103ba78fccddab397bb5dea"
IDENTIFIER = "cn.fhf.orchardlab.status"


def signer():
    path = OUT / "tools/rcodesign.exe"
    if not path.exists():
        with urllib.request.urlopen(RELEASE, timeout=60) as response:
            data = response.read(10 << 20)
        if hashlib.sha256(data).hexdigest() != ZIP_SHA:
            raise ValueError("invalid apple-codesign release")
        with ZipFile(io.BytesIO(data)) as package:
            exe, = [m for m in package.infolist() if Path(m.filename).name == path.name]
            payload = package.read(exe)
        if hashlib.sha256(payload).hexdigest() != EXE_SHA:
            raise ValueError("invalid rcodesign executable")
        with path.open("xb") as f:
            f.write(payload)
    if hashlib.sha256(path.read_bytes()).hexdigest() != EXE_SHA:
        raise ValueError("unexpected rcodesign executable")
    return path


def build(llvm, target):
    lld = OUT / "tools/rust/lib/rustlib/x86_64-pc-windows-gnu/bin/rust-lld.exe"
    libraries = {
        "/usr/lib/libSystem.B.dylib": ["_dlopen", "_sysctlbyname", "_sleep"],
        "/usr/lib/libobjc.A.dylib": ["_objc_getClass", "_objc_msgSend", "_objc_autoreleasePoolPush",
                                    "_objc_autoreleasePoolPop", "_objc_retain", "_objc_release", "_objc_retainAutoreleasedReturnValue",
                                    "_objc_storeStrong", "_objc_retainAutorelease", "_objc_autoreleaseReturnValue"],
        "/System/Library/Frameworks/Foundation.framework/Foundation": ["_OBJC_CLASS_$_NSString"],
    }
    with tempfile.TemporaryDirectory(dir=OUT / "tmp") as tmp:
        d = Path(tmp)
        env = {**os.environ, "TMP": str(d), "TEMP": str(d), "TMPDIR": str(d), "ZERO_AR_DATE": "1"}
        obj = d / "status.o"
        stubs = []
        for name, symbols in libraries.items():
            stub = d / (Path(name).name + ".tbd")
            stub.write_text(f"--- !tapi-tbd-v3\narchs: [ arm64 ]\nplatform: ios\n"
                            f"install-name: '{name}'\nexports:\n  - archs: [ arm64 ]\n"
                            f"    symbols: [ {', '.join(symbols)} ]\n...\n", encoding="utf-8")
            stubs.append(stub.name)
        subprocess.run([llvm / "clang.exe", "-target", "arm64-apple-ios16.0", "-Os", "-ffreestanding",
                        "-fobjc-arc", "-Wall", "-Wextra", "-Werror", "-c",
                        ROOT / "native/guest/status.m", "-o", obj], env=env, check=True)
        binary = d / "orchard-status"
        subprocess.run([lld, "-flavor", "darwin", "-fixup_chains", "-objc_relative_method_lists",
                        "-arch", "arm64", "-platform_version", "ios", "16.0", "16.0",
                        "-no_adhoc_codesign", "-e", "_main", "-o", binary.name, obj.name, *stubs],
                       cwd=d, env=env, check=True)
        # This is a development binary for the guest only. It has one
        # SystemStatus domain. No device certificate or signing identity.
        entitlements = d / "status.plist"
        entitlements.write_bytes(plistlib.dumps({
            "com.apple.systemstatus.publisher.domains": ["status-bar-overrides"],
        }))
        subprocess.run([signer(), "sign", "--timestamp-url", "none", "--binary-identifier", IDENTIFIER, "--entitlements-xml-file",
                        entitlements.name, binary.name], cwd=d, env=env, check=True)
        data = binary.read_bytes()
        if (len(data) > 256 << 10 or struct.unpack_from("<4I", data) != (0xfeedfacf, 0x100000c, 0, 2)
                or b"status-bar-overrides" not in data):
            raise ValueError("invalid status publisher")
        target.parent.mkdir(parents=True, exist_ok=True)
        if not target.exists() or target.read_bytes() != data:
            binary.replace(target)


if __name__ == "__main__":
    build(Path(sys.argv[1]), Path(sys.argv[2]))
