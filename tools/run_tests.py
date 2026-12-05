#!/usr/bin/env python3
"""Builds and runs Murmur's tests with the SDK's zig (native), from any folder:

    python tools/run_tests.py            engine checks (tests/dsp_test.cpp) + program renders (tests/render_test.cpp)
    python tools/run_tests.py dsp        engine checks only

Renders land in build/renders/NN Name.wav.
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.dirname(HERE)
SDK = os.path.abspath(os.environ.get("MPC_SDK") or os.path.join(PROJ, "..", ".."))
ZIGPY = os.path.join(SDK, ".sdk-tools", "zigenv", "Scripts", "python.exe")
if not os.path.isfile(ZIGPY):
    ZIGPY = os.path.join(SDK, ".sdk-tools", "zigenv", "bin", "python")
EXE = ".exe" if os.name == "nt" else ""
FLAGS = ["-std=c++17", "-O2", "-Wall", "-Wextra", "-Wshadow", "-Werror", "-I" + os.path.join(SDK, "framework")]


def build_run(src, name, args=(), env=None):
    exe = os.path.join(PROJ, "build", name + EXE)
    os.makedirs(os.path.dirname(exe), exist_ok=True)
    print("== %s" % name, flush=True)
    subprocess.check_call([ZIGPY, "-m", "ziglang", "c++"] + FLAGS + [os.path.join(PROJ, "tests", src), "-o", exe])
    return subprocess.call([exe] + list(args), cwd=PROJ, env=env)


def main():
    rc = build_run("dsp_test.cpp", "dsp_test")
    if len(sys.argv) > 1 and sys.argv[1] == "dsp":
        return rc
    renders = os.path.join(PROJ, "build", "renders")
    os.makedirs(renders, exist_ok=True)
    env = dict(os.environ, MPC_PLUGIN_FOLDER=PROJ)
    rc |= build_run("render_test.cpp", "render_test", [renders], env)
    return rc


if __name__ == "__main__":
    sys.exit(main())
