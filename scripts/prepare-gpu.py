# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay iDroid and Honguo's GPU patches in one private tree per dependency."""
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import runpy
import subprocess
import tempfile

BASE = Path(__file__).resolve().parents[1]
UP = BASE / "out/native-src/idroid"
PORT = BASE / "out/native-src/honguo/app/ports/idroid"
STORE = BASE / "out/gpu"
PHONE = {
    "reims-vgpu": ("ohos-staging-spares.patch", "72dfcaab6b09429e512a545357af7db914ab23dd"),
    "metal2vulkan": ("maleoon-fetch.patch", "690bea5a2817f6c2040d252246f987294745533c"),
}


def git(repo, *args, read=False):
    cmd = ["git", "-c", "core.autocrlf=false", "-c", "core.safecrlf=false",
           "-c", "core.longpaths=true", "-C", str(repo), *args]
    if read:
        return subprocess.check_output(cmd, text=True).strip()
    subprocess.run(cmd, check=True, timeout=300)


def check(repo, tree):
    if git(repo, "write-tree", read=True) != tree:
        raise RuntimeError(f"unexpected GPU tree for {repo.name}, expected {tree}")
    git(repo, "diff-files", "--quiet")
    if git(repo, "ls-files", "--others", "--exclude-standard", read=True):
        raise RuntimeError(f"unexpected files in {repo}")


def apply_phone(tree, name, honguo):
    patch, expected = PHONE[name]
    if git(tree, "write-tree", read=True) == honguo:
        check(tree, honguo)
        git(tree, "apply", "--index", "--whitespace=nowarn", str(BASE / "patches" / patch))
    check(tree, expected)


def prepare(name):
    pin = (UP / "gpu/sources.lock").read_text(encoding="utf8")
    (_, url, commit), = [line.split() for line in pin.splitlines() if line.startswith(name + " ")]
    if not re.fullmatch("[0-9a-f]{40}", commit) or url != f"https://github.com/steelbrain/{name}":
        raise RuntimeError("unexpected GPU pin")
    trees = json.loads((PORT / "gpu/trees.json").read_text(encoding="utf8"))[name]
    final = STORE / name
    if final.exists():
        apply_phone(final, name, trees["honguo"])
        return
    with tempfile.TemporaryDirectory(prefix="build-", dir=STORE) as tmp:
        tree = Path(tmp) / name
        tree.mkdir()
        git(tree, "init", "-q")
        git(tree, "fetch", "--quiet", "--no-tags", "--depth=1", url, commit)
        git(tree, "checkout", "--detach", "-q", commit)
        if name == "reims-vgpu":
            # The upstream CLI uses Path.write_text, which can convert LF to CRLF on Windows.
            rewrite = runpy.run_path(str(UP / "gpu/patches/reims-vgpu/android-as-linux.py"))["rewrite"]
            for suffix in ("", "-c", "-graphics", "-video", "-vulkan"):
                folder = tree / "crates" / ("reims-vgpu" + suffix)
                for path in folder.rglob("*"):
                    if path.is_file() and path.suffix in (".rs", ".toml"):
                        data, changed = rewrite(path.read_bytes().decode("utf8"))
                        if changed:
                            path.write_bytes(data.encode("utf8"))
            git(tree, "add", "-u", "crates")
        for project, base in (("idroid", UP), ("honguo", PORT)):
            folder = base / "gpu/patches" / name
            series = (folder / "series").read_text(encoding="utf8").splitlines()
            for patch in series:
                if Path(patch).name != patch or not patch.endswith(".patch"):
                    raise ValueError("invalid GPU patch path")
                git(tree, "apply", "--index", "--whitespace=nowarn", str(folder / patch))
            check(tree, trees[project])
            print(name, project, len(series), trees[project], flush=True)
        apply_phone(tree, name, trees["honguo"])
        tree.rename(final)


if __name__ == "__main__":
    STORE.mkdir(parents=True, exist_ok=True)
    with ThreadPoolExecutor(max_workers=2) as pool:
        list(pool.map(prepare, PHONE))
