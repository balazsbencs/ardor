#!/usr/bin/env python3
"""Prepare a CMake FetchContent cache directory and print CMake -D arguments.

For each FetchContent_Declare() with a pinned commit GIT_TAG in the supplied
CMakeLists.txt files, checks whether <cache_dir>/<name>-src already matches
that commit (and required submodules). Valid checkouts are passed via
-DFETCHCONTENT_SOURCE_DIR_<NAME>=... so CMake skips re-cloning and network
checks; stale or incomplete checkouts are removed so CMake clones cleanly.
"""

from __future__ import annotations

import pathlib
import re
import shutil
import subprocess
import sys

REQUIRED_SUBPATHS = {
    "miniaudio": "miniaudio.h",
    "neuralampmodelercore": "Dependencies/eigen/Eigen",
    "lvgl": "lvgl.h",
    "ardor_clap_sdk": "include/clap/clap.h",
    "ardor_speexdsp": "libspeexdsp/resample.c",
    "nam_clap_sdk": "include/clap/clap.h",
    "nam_speex": "libspeexdsp/resample.c",
}

DECLARE_RE = re.compile(r"FetchContent_Declare\s*\((.*?)\)", re.DOTALL)
TAG_RE = re.compile(r"\bGIT_TAG\s+([0-9a-fA-F]{40})\b")


def extract_deps(cmake_files: list[pathlib.Path]) -> list[tuple[str, str]]:
    deps: list[tuple[str, str]] = []
    seen: set[str] = set()
    for path in cmake_files:
        text = path.read_text(encoding="utf-8")
        # Strip CMake comments so commented tags cannot match.
        stripped = "\n".join(line.split("#", 1)[0] for line in text.splitlines())
        for match in DECLARE_RE.finditer(stripped):
            body = match.group(1).strip()
            tokens = body.split()
            if not tokens:
                continue
            name = tokens[0]
            tag_match = TAG_RE.search(body)
            if not tag_match:
                continue
            key = name.lower()
            if key not in seen:
                seen.add(key)
                deps.append((name, tag_match.group(1).lower()))
    return deps


def checkout_matches(src_dir: pathlib.Path, expected_sha: str, key: str) -> bool:
    if not (src_dir / ".git").exists():
        return False
    required = REQUIRED_SUBPATHS.get(key)
    if required and not (src_dir / required).exists():
        return False
    proc = subprocess.run(
        ["git", "-C", str(src_dir), "rev-parse", "HEAD"],
        capture_output=True,
        text=True,
        check=False,
    )
    return proc.returncode == 0 and proc.stdout.strip().lower() == expected_sha


def clean_build_dirs(cache_dir: pathlib.Path) -> None:
    if not cache_dir.is_dir():
        return
    for entry in cache_dir.iterdir():
        if entry.is_dir() and (entry.name.endswith("-build") or entry.name.endswith("-subbuild")):
            shutil.rmtree(entry, ignore_errors=True)


def main(argv: list[str]) -> int:
    if len(argv) < 2:
        sys.stderr.write("usage: cmake-fetchcontent-args.py [--clean-only] <cache_dir> [CMakeLists.txt ...]\n")
        return 2

    clean_only = False
    args = argv[1:]
    if args[0] == "--clean-only":
        clean_only = True
        args = args[1:]

    if not args:
        sys.stderr.write("cache_dir is required\n")
        return 2

    cache_dir = pathlib.Path(args[0]).resolve()
    cache_dir.mkdir(parents=True, exist_ok=True)
    clean_build_dirs(cache_dir)
    if clean_only:
        return 0

    cmake_files = [pathlib.Path(p) for p in args[1:]]
    out = [f"-DFETCHCONTENT_BASE_DIR={cache_dir.as_posix()}"]
    for name, expected_sha in extract_deps(cmake_files):
        key = name.lower()
        src_dir = cache_dir / f"{key}-src"
        if checkout_matches(src_dir, expected_sha, key):
            out.append(f"-DFETCHCONTENT_SOURCE_DIR_{name.upper()}={src_dir.as_posix()}")
        elif src_dir.exists():
            shutil.rmtree(src_dir, ignore_errors=True)

    for item in out:
        print(item)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
