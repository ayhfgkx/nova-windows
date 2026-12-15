"""Compile and run the Nova letter-locator diagnostic trace test.

The harness injects the production routing methods from WeaselTSF/KeyEventSink.cpp,
so the trace hooks under test are the real ones. The switch reader is injected
(no registry access at all) and the log directory is redirected through %TEMP%.
No IME is registered or installed.

Run in a VS Developer Prompt for x64 or x86:
    python nova/tests/run_letter_jump_trace_test.py
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "WeaselTSF/KeyEventSink.cpp"
TEST = ROOT / "nova/tests/letter_jump_trace_test.cpp"
BUILD = ROOT / "build/letter-jump-trace"

METHODS = {
    "_RouteLetterJumpKey": r"bool WeaselTSF::",
    "_NovaReplayLetter": r"bool WeaselTSF::",
    "_DispatchLetterJump": r"bool WeaselTSF::",
    "_LetterJumpLetters": r"const std::array<bool, 26>& WeaselTSF::",
    "_LetterJumpAuthorized": r"bool WeaselTSF::",
    "_LetterJumpArmed": r"bool WeaselTSF::",
    "_RefreshLetterJumpPreservedKeys": r"void WeaselTSF::",
    "OnPreservedKey": r"STDMETHODIMP WeaselTSF::",
    "OnSetFocus": r"STDMETHODIMP WeaselTSF::",
}
HELPERS = {
    "LetterJumpGuid": r"GUID ",
    "LetterJumpNativeModifiers": r"UINT ",
}


def extract(source, name, prefix):
    match = re.search(r"^" + prefix + re.escape(name) + r"\([^{};]*\)\s*(?:const\s*)?\{", source, re.M)
    if not match:
        raise ValueError("missing production method: " + name)
    depth = 1
    i = match.end()
    state = "code"
    while i < len(source) and depth:
        c = source[i]
        n = source[i + 1] if i + 1 < len(source) else ""
        if state == "code":
            if c == "/" and n == "/":
                state = "line"
                i += 2
                continue
            if c == "/" and n == "*":
                state = "block"
                i += 2
                continue
            if c == '"':
                state = "string"
            elif c == "'":
                state = "char"
            elif c == "{":
                depth += 1
            elif c == "}":
                depth -= 1
        elif state == "line":
            if c == "\n":
                state = "code"
        elif state == "block":
            if c == "*" and n == "/":
                state = "code"
                i += 2
                continue
        elif state in ("string", "char"):
            if c == "\\":
                i += 2
                continue
            if (state == "string" and c == '"') or (state == "char" and c == "'"):
                state = "code"
        i += 1
    if depth:
        raise ValueError("unbalanced production method: " + name)
    return source[match.start():i]


def build_code(source, test_source):
    helpers = "\n\n".join(extract(source, name, prefix) for name, prefix in HELPERS.items())
    methods = "\n\n".join(extract(source, name, prefix) for name, prefix in METHODS.items())
    production = helpers + "\n\n" + methods
    marker = "// @PRODUCTION_METHODS@"
    if test_source.count(marker) != 1:
        raise ValueError("test source must carry exactly one " + marker + " marker")
    return test_source.replace(marker, production)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    source = SOURCE.read_text(encoding="utf-8-sig")
    test_source = TEST.read_text(encoding="utf-8-sig")
    code = build_code(source, test_source)

    if args.self_test:
        # The four ordinary callbacks must stay byte-identical to the official
        # fallback (run_official_tsf_input_test.py compares them with upstream),
        # so the anonymous key-entry hook lives in the shared routing entry.
        for name in ("OnTestKeyDown", "OnKeyDown", "OnTestKeyUp", "OnKeyUp"):
            body = extract(source, name, r"STDMETHODIMP WeaselTSF::")
            assert "nova::trace" not in body, name + ": official callback must stay untouched"
        assert "nova::trace::KeyEntry" in code
        assert 'nova::trace::Decision(bypassDecision' in code
        assert '"alt_bypass", "ctrl_bypass"' in code
        assert 'nova::trace::Decision("letter_passthrough_nomodifier"' in code
        assert 'nova::trace::Decision("letter_eaten_authorized"' in code
        assert 'nova::trace::Decision("letter_eaten_not_authorized"' in code
        assert 'nova::trace::Decision("letter_held_branch"' in code
        assert 'nova::trace::Decision("not_a_letter"' in code
        assert "nova::trace::Dispatch(" in code
        assert 'nova::trace::Composition("key_route_dispatch"' in code
        assert "nova::trace::Preserved(" in code
        assert "nova::trace::PreserveCounts(" in code
        assert "nova::trace::Focus(" in code
        assert "nova::trace::Enabled()" in code
        assert "kFeatureLetters[] = {'Q', 'J', 'X'}" in code
        print("PASS: production extraction and trace hook presence; no compile or execution")
        return

    compiler = shutil.which("cl")
    if not compiler:
        raise ValueError("cl required; run from a VS Developer Command Prompt")
    BUILD.mkdir(parents=True, exist_ok=True)
    cpp = BUILD / "letter_jump_trace_test.cpp"
    exe = BUILD / "letter_trace_check.exe"
    obj = BUILD / "letter_trace_check.obj"
    cpp.write_text(code, encoding="utf-8")
    env = os.environ.copy()
    env.pop("CL", None)
    env.pop("_CL_", None)
    command = [compiler, "/nologo", "/std:c++17", "/EHsc", "/W4", "/WX", "/utf-8", "/UNDEBUG",
               "/I" + str(ROOT / "include"), str(cpp), "/Fo" + str(obj), "/Fe" + str(exe),
               "User32.lib", "advapi32.lib"]
    print("compile: " + " ".join(command), flush=True)
    subprocess.run(command, cwd=ROOT, env=env, check=True, timeout=180)
    print("run: " + str(exe), flush=True)
    result = subprocess.run([str(exe)], cwd=ROOT, env=env, timeout=60)
    if result.returncode != 0:
        raise SystemExit("trace test failed with exit code %d" % result.returncode)


if __name__ == "__main__":
    main()
