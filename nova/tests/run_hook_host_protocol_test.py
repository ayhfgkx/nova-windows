"""Build and execute the production helper and its shared kernel (no real hook/UAC)."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build/hook-host-test"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--arch", default="native")
    args = parser.parse_args()
    compiler = shutil.which("cl")
    if not compiler:
        raise SystemExit("cl required; call vcvarsall.bat x64 or x86 first")
    out = BUILD / args.arch
    out.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env.pop("CL", None)
    env.pop("_CL_", None)
    for source, name, arguments in [
        (ROOT / "nova/tests/hook_host_protocol_test.cpp", "hook_host_protocol_test", []),
        (ROOT / "nova/hookhost/hook_host.cpp", "NovaKeyHookHost", ["--self-test"]),
    ]:
        exe = out / (name + ".exe")
        command = [compiler, "/nologo", "/std:c++17", "/EHsc", "/W4", "/WX", "/utf-8",
                   "/MT", "/D_WIN32_WINNT=0x0601", "/I" + str(ROOT / "include"), str(source),
                   "/Fo" + str(out / (name + ".obj")), "/Fe" + str(exe),
                   "user32.lib", "advapi32.lib", "shell32.lib"]
        print("compile:", name, flush=True)
        subprocess.run(command, cwd=ROOT, env=env, check=True, timeout=180)
        print("run:", str(exe), *arguments, flush=True)
        subprocess.run([str(exe), *arguments], cwd=ROOT, env=env, check=True, timeout=30)
    print("PASS: production helper build and shared kernel self-test; physical hooks/UAC not exercised")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
