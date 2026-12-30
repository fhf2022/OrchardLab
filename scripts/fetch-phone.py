# SPDX-License-Identifier: GPL-3.0-or-later
"""Resume only the four files selected by iDroid's official phone installer."""
import __future__
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import sys
import time

PROJECT = Path(__file__).resolve().parents[1]
SOURCE = PROJECT / "out/native-src/idroid/docker/fetch-firmware.py"
DEFAULT = Path.home() / "Downloads/OrchardLab/members-24B156"
DEVICE = "iPhone14,7"
CHUNK = 16 << 20


def read_upstream():
    if not SOURCE.is_file():
        raise SystemExit("Run scripts/prepare-native.ps1 first")
    scope = {"__name__": "idroid_fetch", "__file__": str(SOURCE)}
    # The upstream script uses a Python 3.10 type annotation. Postponing
    # annotations also works with the stock Python 3.9 on Windows.
    exec(compile(SOURCE.read_bytes(), str(SOURCE), "exec",
                 flags=__future__.annotations.compiler_flag), scope)
    return scope


def stage_large(api, url, dest, member):
    size = member["csize"]
    if size != member["usize"] or member["method"] != 0:
        raise ValueError("Expected a stored system volume")
    part = dest / (member["basename"] + ".part")
    start = part.stat().st_size if part.exists() else 0
    if start > size:
        raise ValueError("Unexpected incomplete file size")

    def get(offset):
        count = min(CHUNK, size - offset)
        for attempt in range(8):
            try:
                begin = member["data"] + offset
                block = api["http_range"](url, begin, begin + count - 1)
                if len(block) != count:
                    raise IOError("short range")
                return block
            except (OSError, RuntimeError):
                if attempt == 7:
                    raise
                time.sleep(min(2 ** attempt, 15))

    with part.open("ab") as output, ThreadPoolExecutor(5) as pool:
        queue = {}
        for i in range(start, size, CHUNK):
            for j in range(i, min(i + CHUNK * 7, size), CHUNK):
                if j not in queue:
                    queue[j] = pool.submit(get, j)
            output.write(queue.pop(i).result())
            output.flush()
            if (i - start) % (CHUNK * 8) == 0 or output.tell() == size:
                print(f"{member['basename']}: {output.tell() >> 20} / {size >> 20} MiB", flush=True)
    # fetch_member checks the central directory CRC before publishing.


def main(dest):
    api = read_upstream()
    dev = api["DEVICES"][DEVICE]
    url = dev["url"]
    if not url.startswith("https://updates.cdn-apple.com/") or "24B156" not in url:
        raise ValueError("Unexpected firmware source")
    plan = api["parse_zip_plan"](url, dev["members"])
    if len(plan) != 4 or sum(m["usize"] for m in plan) != 10821355888:
        raise ValueError("Wrong firmware revision")
    dest.mkdir(parents=True, exist_ok=True)
    for member in plan:
        target = dest / member["basename"]
        if target.exists():
            if target.stat().st_size != member["usize"] or api["file_crc32"](target) != member["crc"]:
                raise ValueError(f"Different file already present: {target}")
            print(f"Verified {target.name}", flush=True)
            continue
        if member["usize"] > 1 << 30:
            stage_large(api, url, dest, member)
        api["fetch_member"](url, str(dest), member)


if __name__ == "__main__":
    main(Path(sys.argv[1]) if len(sys.argv) == 2 else DEFAULT)
