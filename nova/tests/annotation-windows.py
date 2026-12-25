"""Compile Windows front ends and replay annotations using isolated copies, never install."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import subprocess
import tarfile
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("host", nargs="?", default="oliver@192.168.1.240")
parser.add_argument("--prepare-only", action="store_true")
parser.add_argument("--packages", type=Path, help="verified offline preview directory")
parser.add_argument("--use-build-output", action="store_true",
                    help="reuse package.sh binaries and verify staged Lua instead of rebuilding")
parser.add_argument("--component", action="store_true", help="test the exact component-lookup market archive")
args = parser.parse_args()
if not re.fullmatch(r"[\w.]+@[\w.-]+", args.host):
    parser.error("expected user@host")
win = Path(__file__).resolve().parents[2]
mac = win.parent / "nova-macos"
market = Path(os.environ.get("NOVA_MARKET_REPO", win.parent / "nova-plugins"))
remote = "C:/nova/ann-" + secrets.token_hex(6)
ssh = ["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=8", "-o", "StrictHostKeyChecking=yes", args.host]
# Reuse the pinned VS setup and solution build. Use existing third-party deps
# read-only, no modification of C:\nova\src or the regular build checkout.
batch = (win / "nova/win-setup/build.bat").read_text()
start = batch.index("echo [build] == ggml dynamic backends")
end = batch.index("echo [build] == weasel x64")
if args.use_build_output:
    end = batch.index("echo [build] BUILD_OK")
batch = (batch[:start] + batch[end:]).replace(
    r'set "BOOST_ROOT=%R%', r'set "BOOST_ROOT=C:\nova').replace(
    r'set "LR=%R%', r'set "LR=C:\nova').replace(
    r'%R%\ggml-install', r'C:\nova\ggml-install')
batch = batch[:batch.index("\n:ggml\n")] + batch[batch.index("\n:weasel64\n"):]
# Export the known-good path before build.bat's SETLOCAL scope ends. A
# second FOR /F around a quoted vswhere path loses quotes under cmd /c.
success = "echo [build] BUILD_OK\nexit /b 0"
if batch.count(success) != 1 or "call :find_vs" not in batch:
    raise RuntimeError("Windows toolchain setup changed; update annotation harness")
batch = batch.replace(success, 'echo [build] BUILD_OK\nendlocal & set "ANN_VCVARS=%VCVARS%"\nexit /b 0')
if args.use_build_output:
    batch = batch.replace("echo [build] BUILD_OK", "echo [test] Reusing package.sh output")
src = (mac / "scripts/test-sentence-invariants.sh").read_text()
driver = src.split('cat > "$TMP/test.cc" << \'EOF\'\n', 1)[1].split('  // 1. Tail real-word',1)[0]
driver = driver.replace('"librime/src/rime_api.h"', '"rime_api.h"').replace(
    '#include "scripts/annotation-replay.inc"', '')
if args.use_build_output:
    driver += '#include "scripts/issues-beta10.inc"\n'
if args.component:
    driver += '#include "scripts/component-lookup.inc"\n'
driver += '  api->destroy_session(sid); api->finalize(); return failures ? 1 : 0;\n}\n'
cmd = r"""@echo off
setlocal
cd /d "%~dp0" || exit /b 1
chcp 65001 >nul
set "ANN_VCVARS="
set "NOVA_ROOT=%CD%"
if not exist nova-windows\output mkdir nova-windows\output
set "NOVA_APP_VERSION=1.0.6.3"
call nova-windows\nova\win-setup\annotation.bat || exit /b 1
cd /d "%NOVA_ROOT%"
echo [test] == load x64 compiler
if not defined ANN_VCVARS (echo [test] Missing ANN_VCVARS & exit /b 1)
if not exist "%ANN_VCVARS%" (echo [test] vcvarsall.bat not found & exit /b 1)
call "%ANN_VCVARS%" x64 || exit /b 1
where cl.exe || exit /b 1
cd /d "%NOVA_ROOT%" || exit /b 1
mkdir scratch || exit /b 1
set "TEMP=%NOVA_ROOT%\scratch"
set "TMP=%TEMP%"
echo [test] == nova-ui
cd /d "%NOVA_ROOT%\nova-macos\nova-ui"
cl /nologo /utf-8 /EHsc /std:c++17 /DNOMINMAX tests\test_nova_ui.cc src\layout.cc src\model.cc src\skin_plan.cc src\theme.cc /Fe:ui.exe || exit /b 1
ui.exe || exit /b 1
cd /d "%NOVA_ROOT%"
echo [test] == compile replay driver
set "lr=C:\nova\src\librime\dist"
cl /nologo /utf-8 /EHsc /std:c++17 /DNOMINMAX /I"%lr%\include" driver.cpp "%lr%\lib\rime.lib" /Fe:probe.exe || exit /b 1
set "out=C:\nova\nova-windows\output"
echo [test] == copy isolated package data
if not exist "%out%\nova-data\lua\nova_hooks.lua" (echo [test] Missing nova-data; run nova/package.sh first & exit /b 1)
xcopy "%out%\nova-data" shared\ /E /I /Q /Y >nul || exit /b 1
STAGE_RUNTIME
cl /nologo /utf-8 /EHsc /std:c++17 /Inova-windows\include check.cpp /Fe:check.exe || exit /b 1
for %%p in (aux-code-hint keymap-letter-cursor) do (
  powershell -NoProfile -Command "if ((Get-FileHash '%%p.novaplugin' -Algorithm SHA256).Hash -ne (Get-Content '%%p.sha256')) {exit 1}" || exit /b 1
  mkdir %%p || exit /b 1
  tar -xf %%p.novaplugin -C %%p || exit /b 1
  check.exe %%p || exit /b 1
)
mkdir user\nova_lm
mkdir log
set "NOVA_ANNOTATION_EXAMPLE=REMOTE/aux-code-hint/"
set "NOVA_ANNOTATION_DIR=REMOTE/aux-code-hint/"
set "NOVA_NAVIGATION_DIR=REMOTE/keymap-letter-cursor/"
echo [test] == navigation and annotation replay
probe.exe REMOTE/shared REMOTE/user REMOTE/log || exit /b 1
echo WINDOWS_ANNOTATION_OK
""".replace("REMOTE",remote)
if args.use_build_output:
    runtime = r"""copy /y "%out%\*.dll" . >nul || exit /b 1
fc /b rime.dll "%lr%\lib\rime.dll" || exit /b 1
for %%f in (lua\*.lua) do (
  fc /b "%%f" "shared\lua\%%~nxf" >nul || (echo [test] Stale package: %%f & exit /b 1)
)"""
else:
    runtime = r"""copy /y nova-windows\output\*.dll . >nul || exit /b 1
copy /y lua\*.lua shared\lua\ >nul || exit /b 1"""
cmd = cmd.replace("STAGE_RUNTIME", runtime)
if args.component:
    cmd = cmd.replace("(aux-code-hint keymap-letter-cursor)", "(aux-code-hint keymap-letter-cursor component-lookup)")
    cmd = cmd.replace(f"probe.exe {remote}/",
                      f'set "NOVA_COMPONENT_DIR={remote}/component-lookup/"\nprobe.exe {remote}/')
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    packages = args.packages or root / "preview"
    tool = market / "scripts/preview_hooks.py"
    if not args.packages:
        subprocess.run(["python3", "-B", tool, packages], check=True)
    subprocess.run(["python3", "-B", tool, "--verify", packages], check=True)
    with tarfile.open(root/"input.tar", "w") as tar:
        def add(path, name):
            if path.is_file() and not path.is_symlink():
                tar.add(path, name, recursive=False)
        for name in subprocess.check_output(["git","ls-files","-z"],cwd=win).decode().split("\0"):
            if name and (name.startswith(("Weasel", "RimeWithWeasel/", "NovaPlugins/", "NovaSkinRenderer/",
                                         "include/", "test/", "resource/", "nova/win-setup/", "lib/", "lib64/"))
                         or name in ("weasel.props.template", "weasel.sln", "render.js")
                         or name.startswith("output/") and name.endswith(".js")):
                add(win/name, "nova-windows/"+name)
        for sub in ("src","include","tests","themes","schema"):
            for p in (mac/"nova-ui"/sub).rglob("*"):
                add(p, "nova-macos/"+p.relative_to(mac).as_posix())
        if args.use_build_output:
            add(mac/"scripts/issues-beta10.inc", "scripts/issues-beta10.inc")
        add(mac/"scripts/navigation-replay.inc", "scripts/navigation-replay.inc")
        add(win/"nova/tests/plugins/novaplugin_check.cpp", "check.cpp")
        for p in (mac/"nova-schema/lua").glob("*.lua"):
            add(p, "lua/"+p.name)
        archives = [packages / (pid + ".novaplugin") for pid in ("aux-code-hint", "keymap-letter-cursor")]
        if args.component:
            add(mac/"scripts/component-lookup.inc", "scripts/component-lookup.inc")
            archive = market / "dist/component-lookup.novaplugin"
            entries = json.loads((market / "registry.json").read_text(encoding="utf-8"))["plugins"]
            entry, = [e for e in entries if e["id"] == "component-lookup"]
            if hashlib.sha256(archive.read_bytes()).hexdigest() != entry["sha256"]:
                raise ValueError("component-lookup archive differs from registry")
            archives.append(archive)
        for p in archives:
            pid = p.stem
            add(p, p.name)
            digest = root / (pid + ".sha256")
            digest.write_text(hashlib.sha256(p.read_bytes()).hexdigest(), encoding="ascii")
            add(digest, digest.name)
        for name, data in [("run.cmd",cmd), ("driver.cpp",driver),
                           ("nova-windows/nova/win-setup/annotation.bat",batch)]:
            p=root/Path(name).name
            p.write_bytes(data.replace("\n","\r\n").encode())
            add(p,name)
    if args.prepare_only:
        print("Local test inputs prepared; no SSH or Windows build performed")
    else:
        dest = remote.replace("/","\\")
        subprocess.run(ssh+["cmd /c mkdir "+dest],check=True)
        try:
            with (root/"input.tar").open("rb") as f:
                subprocess.run(ssh+["tar -xf - -C "+remote],stdin=f,check=True)
            result = subprocess.run(ssh+["cmd /c "+dest+"\\run.cmd"])
            if result.returncode:
                raise SystemExit(f"Windows verification failed (exit {result.returncode}); see last [build]/[test] stage")
        finally:
            subprocess.run(ssh+["cmd /c rmdir /s /q "+dest],check=True)
