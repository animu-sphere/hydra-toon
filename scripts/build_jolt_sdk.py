#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Build the deterministic Jolt SDK that `avatarMmdSession` needs, and print its prefix.

The session's physics package refuses a Jolt built with other settings, so these are
the ones `usd-avatar-runtime` releases it with. The sources come from the pinned commit
of Jolt Physics 5.5.0. The prefix is named after the commit, and a finished one is kept.

Needs git, CMake and a C++ compiler (Visual Studio on Windows).

Usage:

    python scripts/build_jolt_sdk.py --out build/jolt-sdk
"""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys


REPOSITORY = "https://github.com/jrouwe/JoltPhysics.git"
# cmake/ToonAvatarSession.cmake looks for a prefix of this name.
COMMIT = "23dadd0e603f1b321142d4c74df07fce85064989"

SETTINGS = {
    "CMAKE_BUILD_TYPE": "Release",
    "INTERPROCEDURAL_OPTIMIZATION": "OFF",
    "DOUBLE_PRECISION": "OFF",
    "CROSS_PLATFORM_DETERMINISTIC": "ON",
    "ENABLE_ALL_WARNINGS": "OFF",
    "GENERATE_DEBUG_SYMBOLS": "OFF",
    "DEBUG_RENDERER_IN_DEBUG_AND_RELEASE": "OFF",
    "PROFILER_IN_DEBUG_AND_RELEASE": "OFF",
    "USE_STATIC_MSVC_RUNTIME_LIBRARY": "OFF",
    "TARGET_UNIT_TESTS": "OFF",
    "TARGET_HELLO_WORLD": "OFF",
    "TARGET_PERFORMANCE_TEST": "OFF",
    "TARGET_SAMPLES": "OFF",
    "TARGET_VIEWER": "OFF",
}


def run(*command: str) -> None:
    subprocess.run(command, check=True, stdout=sys.stderr)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    for tool in ("git", "cmake"):
        if shutil.which(tool) is None:
            parser.error(f"{tool} is not on PATH")
    out = args.out.resolve()
    prefix = out / COMMIT
    if not prefix.is_dir():
        source = out / "source"
        build = out / "build"
        staged = out / "install"
        if not (source / ".git").is_dir():
            run("git", "init", "--quiet", str(source))
        run("git", "-C", str(source), "fetch", "--quiet", "--depth", "1", REPOSITORY, COMMIT)
        run("git", "-C", str(source), "checkout", "--quiet", "--detach", COMMIT)
        configure = ["cmake", "-S", str(source / "Build"), "-B", str(build), f"-DCMAKE_INSTALL_PREFIX={staged}"]
        configure += [f"-D{name}={value}" for name, value in SETTINGS.items()]
        configure += ["-A", "x64"] if os.name == "nt" else ["-DCMAKE_POSITION_INDEPENDENT_CODE=ON"]
        run(*configure)
        run("cmake", "--build", str(build), "--config", "Release", "--target", "Jolt", "--parallel")
        run("cmake", "--install", str(build), "--config", "Release")
        # Named only once complete, so an interrupted build is not taken for one.
        staged.rename(prefix)
    print(prefix.as_posix())
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
