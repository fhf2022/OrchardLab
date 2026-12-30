# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a self-contained arm64 UIKit test for input, networking, sound, graphics and documents."""
import argparse
import io
import math
import wave
import os
from pathlib import Path
import plistlib
import struct
import subprocess
import tempfile
from zipfile import ZipFile, ZIP_DEFLATED


def check_image(data, opts):
    """Reject a mislinked test before it can replace an installed copy."""
    magic, cpu, subtype, kind, count, total = struct.unpack_from("<6I", data)
    if (magic, cpu, subtype, kind) != (0xFEEDFACF, 0x0100000C, 0, 2):
        raise ValueError("expected an arm64 executable")
    cursor, end = 32, 32 + total
    if end > len(data):
        raise ValueError("truncated load commands")
    commands = {}
    sections = set()
    for _ in range(count):
        cmd, size = struct.unpack_from("<II", data, cursor)
        if size < 8 or size % 8 or cursor + size > end:
            raise ValueError("invalid load command")
        if cmd == 0x19:  # LC_SEGMENT_64
            nsects = struct.unpack_from("<I", data, cursor + 64)[0]
            if 72 + nsects * 80 != size:
                raise ValueError("wrong section count")
            for pos in range(cursor + 72, cursor + size, 80):
                sections.add(data[pos:pos+16].rstrip(b"\0"))
        commands[cmd] = cursor
        cursor += size
    if cursor != end or 0x1D not in commands or 0x32 not in commands:
        raise ValueError("missing signature command or build version")
    if struct.unpack_from("<I", data, commands[0x32] + 8)[0] != 2:
        raise ValueError("expected iOS device platform")
    if ((0x80000034 in commands) != opts.modern_link or
            (b"__objc_classlist" in sections) != opts.static_class or
            (b"__cfstring" in sections) != opts.literal_strings):
        raise ValueError("linker output does not match the requested ABI test")


def calibration_wav():
    """One quiet 400 ms calibration signal with 10 ms ramps, no external assets."""
    rate = 48000
    n = rate * 2 // 5
    peak = 1100
    pcm = bytearray()
    for i in range(n):
        envelope = min(1, i / 480, (n - 1 - i) / 480)
        pcm.extend(struct.pack("<h", round(peak * envelope * math.sin(2 * math.pi * 600 * i / rate))))
    stream = io.BytesIO()
    with wave.open(stream, "wb") as w:
        w.setparams((1, 2, rate, n, "NONE", "not compressed"))
        w.writeframes(pcm)
    return stream.getvalue()


def video_fixture(d, env, hd):
    """Three original color bars with different white marker positions. No audio."""
    w, h = 320, 180
    fps = 24 if hd else 6
    frames = bytearray()
    for i, rgb in enumerate(((210, 40, 40), (40, 210, 40), (40, 40, 210))):
        for j in range(fps):
            frame = bytearray(bytes(rgb) * (w * h))
            marker = 16 + 100 * i
            if hd:
                marker = 8 + 4 * (i * fps + j)
            length = 24 if hd else 88
            for line in range(145, 157):
                pos = (line * w + marker) * 3
                frame[pos:pos + length * 3] = bytes((255, 255, 255)) * length
            frames.extend(frame)
    target = d / "colors.mp4"
    # The HD sample exercises presentation reordering and inter-frame prediction.
    config = (["-vf", "scale=1280:720:flags=neighbor", "-profile:v", "high",
               "-bf", "2", "-x264-params", "b-adapt=0:scenecut=0"] if hd else
              ["-profile:v", "baseline", "-bf", "0"])
    subprocess.run(["ffmpeg", "-nostdin", "-loglevel", "error", "-f", "rawvideo",
                    "-pix_fmt", "rgb24", "-s", f"{w}x{h}", "-r", str(fps), "-i", "pipe:0",
                    "-an", "-c:v", "libx264", *config, "-pix_fmt", "yuv420p",
                    "-g", str(fps), "-movflags", "+faststart", target],
                   input=bytes(frames), env=env, check=True)
    return target.read_bytes()


def main():
    root = Path(__file__).resolve().parents[1]
    studio = Path(os.environ.get("DEVECO_HOME", r"C:\Program Files\Huawei\DevEco Studio"))
    sdk = Path(os.environ.get("DEVECO_SDK_HOME", studio / "sdk"))
    llvm = sdk / "default/openharmony/native/llvm/bin"
    out = root / "out"
    (out / "tmp").mkdir(parents=True, exist_ok=True)
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("--static-class", action="store_true", help="use clang class metadata")
    args.add_argument("--literal-strings", action="store_true", help="use clang constant strings")
    args.add_argument("--modern-link", action="store_true",
                      help="use the GPU toolchain's Mach-O linker with chained fixups")
    args.add_argument("--hd", action="store_true", help="use the 720p24 H.264 test with B frames (implies --video)")
    args.add_argument("--video", action="store_true",
                      help="put a generated 320x180 H.264 test clip and frame reader into the ABI app")
    args.add_argument("--check-only", action="store_true",
                      help="compile and check in a temporary directory without publishing an IPA")
    opts = args.parse_args()
    if opts.hd:
        opts.video = True
    flags = (["-DPROBE_STATIC_CLASS"] if opts.static_class else []) + (
        ["-DPROBE_LITERAL_STRINGS"] if opts.literal_strings else [])
    arch = "arm64"
    libraries = {
        "/usr/lib/libSystem.B.dylib": ["dyld_stub_binder", "___stack_chk_guard", "___stack_chk_fail"],
        "/usr/lib/libobjc.A.dylib": ["_objc_msgSend", "_objc_alloc", "_objc_autorelease", "_objc_autoreleasePoolPush",
            "_objc_autoreleasePoolPop", "__objc_empty_cache", "_OBJC_METACLASS_$_NSObject",
            "_objc_getClass", "_objc_allocateClassPair", "_objc_registerClassPair", "_class_addMethod",
            "_sel_registerName"],
        "/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation": ["___CFConstantStringClassReference"],
        "/System/Library/Frameworks/Foundation.framework/Foundation": [
            "_NSHomeDirectory", *["_OBJC_CLASS_$_NS" + name for name in (
                "String", "Bundle", "URL", "Thread", "Data", "Date", "FileManager")]],
        "/System/Library/Frameworks/Metal.framework/Metal": ["_MTLCreateSystemDefaultDevice",
            "_OBJC_CLASS_$_MTLTextureDescriptor", "_OBJC_CLASS_$_MTLRenderPassDescriptor"],
        "/System/Library/Frameworks/AVFAudio.framework/AVFAudio": ["_OBJC_CLASS_$_AVAudioPlayer"],
        "/System/Library/Frameworks/UIKit.framework/UIKit": ["_UIApplicationMain", "_OBJC_METACLASS_$_UIResponder"] +
            ["_OBJC_CLASS_$_UI" + name for name in ("Button", "Color", "Font", "Label", "Responder",
                                                    "Screen", "ViewController", "Window", "TextView", "Pasteboard")],
    }
    info = dict(CFBundleIdentifier="cn.fhf.orchardprobe", CFBundleName="OrchardProbe",
                CFBundleDisplayName="Probe", CFBundlePackageType="APPL",
                CFBundleExecutable="OrchardProbe", CFBundleShortVersionString="1.0",
                CFBundleInfoDictionaryVersion="6.0", CFBundleVersion="6", MinimumOSVersion="16.0",
                UIDeviceFamily=[1], LSRequiresIPhoneOS=True, UILaunchScreen={},
                UIFileSharingEnabled=True, LSSupportsOpeningDocumentsInPlace=True,
                UISupportedInterfaceOrientations=["UIInterfaceOrientationPortrait"])
    if opts.video:
        flags.append("-DPROBE_VIDEO")
        libraries["/usr/lib/libSystem.B.dylib"].append("_bzero")
        libraries["/usr/lib/libobjc.A.dylib"].append("_objc_release")
        if opts.hd:
            flags.append("-DPROBE_HD")
        info.update(CFBundleVersion="9" if opts.hd else "8")
        libraries["/System/Library/Frameworks/UIKit.framework/UIKit"] += [
            "_OBJC_CLASS_$_UIImage", "_OBJC_CLASS_$_UIImageView"]
        libraries["/System/Library/Frameworks/AVFoundation.framework/AVFoundation"] = [
            "_OBJC_CLASS_$_AVAssetImageGenerator", "_OBJC_CLASS_$_AVURLAsset",
            "_OBJC_CLASS_$_AVPlayer", "_OBJC_CLASS_$_AVPlayerLayer"]
        libraries["/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics"] = [
            "_CGImageGetWidth", "_CGImageGetHeight", "_CGImageRelease", "_CGColorSpaceCreateDeviceRGB",
            "_CGColorSpaceRelease", "_CGBitmapContextCreate", "_CGContextDrawImage", "_CGContextRelease"]
    linker = [llvm / "ld64.lld.exe"]
    if opts.modern_link:
        lld = out / "tools/rust/lib/rustlib/x86_64-pc-windows-gnu/bin/rust-lld.exe"
        if not lld.is_file():
            raise SystemExit("Build the GPU toolchain before using --modern-link.")
        linker = [lld, "-flavor", "darwin", "-fixup_chains", "-objc_relative_method_lists"]
    # Keep ABI experiments independent of the installed smoke test and its documents.
    diagnostic = opts.modern_link or opts.static_class or opts.literal_strings or opts.video
    executable = "OrchardABI" if diagnostic else "OrchardProbe"
    if diagnostic:
        info.update(CFBundleIdentifier="cn.fhf.orchardabi", CFBundleDisplayName="ABI",
                    CFBundleExecutable=executable, CFBundleName=executable)
        flags.append("-DPROBE_ABI_TEST")
    with tempfile.TemporaryDirectory(dir=out / "tmp") as work:
        d = Path(work)
        stubs = []
        for name, symbols in libraries.items():
            stub = d / (Path(name).name + ".tbd")
            stub.write_text(f"--- !tapi-tbd-v3\narchs: [ {arch} ]\nplatform: ios\n"
                            f"install-name: '{name}'\nexports:\n  - archs: [ {arch} ]\n"
                            f"    symbols: [ {', '.join(symbols)} ]\n...\n", encoding="utf-8")
            stubs.append(stub)
        obj, binary = d / "app.o", d / executable
        env = {**os.environ, "TMP": str(d), "TEMP": str(d), "TMPDIR": str(d)}
        subprocess.run([llvm / "clang.exe", *flags, "-target", arch + "-apple-ios16.0", "-Os",
                        "-ffreestanding", "-fno-objc-arc", "-Wall", "-Wextra", "-Werror",
                        "-c", root / "tests/OrchardProbe.m", "-o", obj], env=env, check=True)
        subprocess.run([*linker, "-arch", arch, "-platform_version", "ios", "16.0",
                        "16.0", "-adhoc_codesign", "-e", "_main", "-o", binary, obj, *stubs],
                       env=env, check=True)
        data = binary.read_bytes()
        check_image(data, opts)
        prefix = f"Payload/{executable}.app/"
        with ZipFile(d / "probe.ipa", "w", compression=ZIP_DEFLATED) as ipa:
            ipa.writestr(prefix + "Info.plist", plistlib.dumps(info, fmt=plistlib.FMT_BINARY))
            ipa.writestr(prefix + binary.name, data)
            ipa.writestr(prefix + "probe.wav", calibration_wav())
            if opts.video:
                ipa.writestr(prefix + "colors.mp4", video_fixture(d, env, opts.hd))
        suffix = ("-static" if opts.static_class else "") + ("-literal" if opts.literal_strings else "")
        if opts.modern_link:
            suffix += "-modern"
        if opts.video:
            suffix += "-video-hd" if opts.hd else "-video"
        target = out / (executable + suffix + ".ipa")
        if opts.check_only:
            print(target.name, "OK")
            return
        (d / "probe.ipa").replace(target)
        print(target, target.stat().st_size, "bytes")


if __name__ == "__main__":
    main()
