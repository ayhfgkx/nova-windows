"""Run in an x64 Native Tools prompt, after build.bat. Never install an input source."""

import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import tempfile
import zipfile


def replay(kit, project):
    # Compare full snapshots, not timing or platform-specific logs.
    def snapshots(blob):
        result = []
        for line in blob.decode("utf8").splitlines():
            uid, top, commit, _, tree = line.split("\t")
            result.append((uid, top, commit, tree))
        return result

    expected = snapshots((kit / "matrix.out").read_bytes())
    archive = kit / "smart-phonoshape.novaplugin"
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    if digest != (kit / "SHA256SUMS").read_text().split()[0]:
        raise ValueError("archive SHA-256 mismatch")
    shared = kit / "shared"
    with tempfile.TemporaryDirectory(prefix="nova-ps-") as tmp:
        work = Path(tmp)
        for name in ("user", "log", "smart-phonoshape"):
            (work / name).mkdir()
        with zipfile.ZipFile(archive) as z:
            if sorted(z.namelist()) != ["README.md", "manifest.yaml", "phonoshape.tsv"]:
                raise ValueError("unexpected plugin members")
            z.extractall(work / "smart-phonoshape")
        for pattern in ("rime.dll", "ggml*.dll"):
            for dll in (project / "output").glob(pattern):
                shutil.copy2(dll, work)
        if not (work / "rime.dll").exists():
            raise FileNotFoundError("build Nova with the matching core before replay")
        cc = [
            "cl",
            "/nologo",
            "/std:c++17",
            "/EHsc",
            "/O2",
            "/utf-8",
            "/I" + str(project / "include"),
        ]
        subprocess.run(
            [*cc, "/Fe:verify.exe", project / "nova/tests/plugins/novaplugin_check.cpp"],
            cwd=work,
            check=True,
        )
        subprocess.run(
            [
                work / "verify.exe",
                "--install",
                work / "smart-phonoshape",
                shared / "plugins",
                work / "user/plugins",
                shared / "nova_quanpin.txt",
            ],
            cwd=work,
            check=True,
        )
        subprocess.run(
            [*cc, "/Fe:probe.exe", kit / "probe.cc", project / "lib64/rime.lib"],
            cwd=work,
            check=True,
        )
        (work / "user/nova.custom.yaml").write_text(
            "patch:\n  translator/enable_user_dict: false\n"
        )
        result = subprocess.run(
            [work / "probe.exe", shared, work / "user", work / "log"],
            cwd=work,
            input=(kit / "matrix.in").read_bytes(),
            stdout=subprocess.PIPE,
            check=True,
        )
        actual = snapshots(result.stdout)
        if len(actual) != len(expected):
            raise ValueError("incomplete Windows replay")
        mismatches = [a[0] for a, b in zip(expected, actual) if a != b]
        if mismatches:
            raise ValueError("candidate, commit or tree differs: " + ", ".join(mismatches))
        records = (work / "user/nova_phonoshape_choices.tsv").read_text(encoding="utf8")
        expected_choices = ["zrm:zrm\tuici\tuiys/ciys/\t诗词\t1"]
        if any(uid == "zrm.zrm.manual" for uid, *_ in expected):
            expected_choices.append("zrm:zrm\tni\tni\t泥\t3")
        if records.splitlines() != expected_choices:
            raise ValueError("learning or undo mismatch")
        print("PASS", len(actual), "rows; archive", digest)


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("kit", type=Path)
    p.add_argument("project", type=Path)
    args = p.parse_args()
    replay(args.kit.resolve(), args.project.resolve())
