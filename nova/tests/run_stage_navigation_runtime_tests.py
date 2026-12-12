"""Offline runtime staging tests using disposable shared/build Git checkouts."""
import hashlib
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.dont_write_bytecode = True
SOURCE = Path(__file__).resolve().parents[1] / "win-setup/stage_navigation_runtime.py"
spec = importlib.util.spec_from_file_location("stage_navigation_runtime", SOURCE)
runtime = importlib.util.module_from_spec(spec)
spec.loader.exec_module(runtime)


class RuntimeStagingTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="nova-stage-test-")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        self.repo = self.root / "nova-windows"
        self.shared = self.root / "nova-macos"
        self.data = self.repo / "output/nova-data"
        self.plugin = self.repo / "nova/plugins/keymap-letter-cursor"
        self.patch = self.repo / "nova/patches/shared-navigation.patch"
        for path in (self.shared / "nova-schema/lua", self.data / "lua", self.data / "plugins",
                     self.plugin, self.patch.parent):
            path.mkdir(parents=True, exist_ok=True)
        self.lua = self.shared / "nova-schema/lua/nova_quanpin.lua"
        self.original = b'local version = "official"\nreturn version\n'
        self.lua.write_bytes(self.original)
        (self.shared / "nova-schema/lua/nova_hooks.lua").write_bytes(b"return {}\n")
        for checkout in (self.shared, self.repo):
            self.git(checkout, "init", "-q")
            self.git(checkout, "config", "core.autocrlf", "false")
            self.git(checkout, "config", "user.name", "Offline staging test")
            self.git(checkout, "config", "user.email", "staging@example.invalid")
            self.git(checkout, "add", ".")
            self.git(checkout, "commit", "--allow-empty", "-qm", "fixture base")
        base = self.git(self.shared, "rev-parse", "HEAD").strip()
        for key, value in (("BUILD_REPO", self.repo), ("SHARED_BASE", base)):
            patcher = mock.patch.object(runtime, key, value)
            patcher.start()
            self.addCleanup(patcher.stop)
        self.lua.write_bytes(b'local navigation = require("nova_navigation")\nreturn navigation\n')
        delta = self.git(self.shared, "diff", "--binary", "HEAD")
        self.lua.write_bytes(self.original)
        delta += ("diff --git a/nova-schema/lua/nova_navigation.lua b/nova-schema/lua/nova_navigation.lua\n"
                  "new file mode 100644\n--- /dev/null\n+++ b/nova-schema/lua/nova_navigation.lua\n"
                  "@@ -0,0 +1 @@\n+return { version = 2 }\n")
        self.patch.write_bytes(delta.encode())
        self.package = {"hook.lua": b"return {}\n", "README.md": b"Test navigation package\n"}
        self.write_manifest()
        for name, content in self.package.items():
            (self.plugin / name).write_bytes(content)
        (self.data / "lua/nova_quanpin.lua").write_bytes(self.original)
        (self.data / "lua/nova_hooks.lua").write_bytes(b"return {}\n")
        self.preserved = {"nova_lm/gpt2.gguf": b"unchanged model",
                          "build/nova_wx.table.bin": b"unchanged dictionary",
                          "plugins/aux-zrm/_aux.tsv": b"unchanged auxiliary table"}
        for name, content in self.preserved.items():
            path = self.data / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)

    def git(self, checkout, *args):
        result = subprocess.run(["git", "-C", str(checkout), *args], capture_output=True,
                                text=True, encoding="utf-8", check=True)
        return result.stdout

    def write_manifest(self, newline="\n"):
        text = "id: keymap-letter-cursor\ntype: hook\nfiles:\n"
        text += "".join(f"  {name}: {hashlib.sha256(content).hexdigest()}\n"
                        for name, content in self.package.items())
        (self.plugin / "manifest.yaml").write_bytes(text.replace("\n", newline).encode())

    def stage(self, **overrides):
        args = dict(shared=self.shared, data=self.data, plugin=self.plugin, patch=self.patch)
        args.update(overrides)
        return runtime.stage(**args)

    def assert_refused_without_writes(self, message=None, **overrides):
        data_before = runtime.files_in(self.data)
        source_before = runtime.files_in(self.shared / "nova-schema/lua")
        with self.assertRaises((ValueError, OSError)) as error:
            self.stage(**overrides)
        if message:
            self.assertIn(message, str(error.exception))
        self.assertEqual(data_before, runtime.files_in(self.data))
        self.assertEqual(source_before, runtime.files_in(self.shared / "nova-schema/lua"))
        self.assertFalse((self.data.parent / "navigation-runtime-source.json").exists())

    def test_patches_and_copies_verified_inputs_preserving_model_and_dicts(self):
        record = self.stage()
        self.assertEqual(record["shared"]["commit"], runtime.SHARED_BASE)
        self.assertEqual(record["shared"]["patch_sha256"], runtime.digest(self.patch.read_bytes()))
        self.assertTrue(any("nova_navigation.lua" in row for row in record["shared"]["changes"]))
        for name, content in runtime.files_in(self.shared / "nova-schema/lua").items():
            self.assertEqual(content, (self.data / "lua" / name).read_bytes())
            self.assertEqual(runtime.digest(content), record["lua"][f"lua/{name}"])
        for name, content in runtime.files_in(self.plugin).items():
            self.assertEqual(content, (self.data / "plugins/keymap-letter-cursor" / name).read_bytes())
            self.assertEqual(runtime.digest(content), record["plugin"]["files"][name])
        for name, content in self.preserved.items():
            self.assertEqual(content, (self.data / name).read_bytes())
        receipt = json.loads((self.data.parent / "navigation-runtime-source.json").read_text(encoding="utf-8"))
        self.assertEqual(record, receipt)

    def test_carrier_crlf_is_recorded_and_staged_bytes_match_shared_checkout(self):
        carrier = self.data / "lua/nova_hooks.lua"
        original = carrier.read_bytes().replace(b"\n", b"\r\n")
        carrier.write_bytes(original)
        record = self.stage()
        row = next(row for row in record["modifications"] if row["path"] == "lua/nova_hooks.lua")
        self.assertEqual(runtime.digest(original), row["before_sha256"])
        self.assertEqual((self.shared / "nova-schema/lua/nova_hooks.lua").read_bytes(), carrier.read_bytes())
        self.assertEqual(record, self.stage())

    def test_repeat_is_idempotent_including_receipt_and_file_mtimes(self):
        first = self.stage()
        paths = list(self.data.rglob("*")) + [self.data.parent / "navigation-runtime-source.json"]
        before = {path: (path.read_bytes(), path.stat().st_mtime_ns) for path in paths if path.is_file()}
        self.assertEqual(first, self.stage())
        self.assertEqual(before, {path: (path.read_bytes(), path.stat().st_mtime_ns) for path in before})

    def test_already_applied_patch_without_receipt_is_accepted(self):
        self.git(self.shared, "apply", str(self.patch))
        self.stage()
        self.assertTrue((self.data / "lua/nova_navigation.lua").is_file())

    def test_plugin_hash_mismatch_refuses_before_patch_or_copy(self):
        (self.plugin / "hook.lua").write_bytes(b"tampered hook")
        self.assert_refused_without_writes("SHA256 mismatch")

    def test_missing_patch_manifest_and_payload_are_fail_closed(self):
        for path in (self.patch, self.plugin / "manifest.yaml", self.plugin / "hook.lua"):
            with self.subTest(path=path.name):
                content = path.read_bytes()
                path.unlink()
                try:
                    self.assert_refused_without_writes()
                finally:
                    path.write_bytes(content)

    def test_unlisted_plugin_file_is_not_copied(self):
        (self.plugin / "extra.lua").write_bytes(b"unsealed")
        self.assert_refused_without_writes("manifest hash mapping")

    def test_wrong_shared_commit_is_rejected(self):
        with mock.patch.object(runtime, "SHARED_BASE", "0" * 40):
            self.assert_refused_without_writes("must be pinned")

    def test_patch_for_another_base_is_rejected(self):
        self.patch.write_bytes(self.patch.read_bytes().replace(b'-local version = "official"',
                                                             b'-local version = "obsolete"'))
        self.assert_refused_without_writes("failed")

    def test_unrelated_shared_lua_changes_are_rejected(self):
        (self.shared / "nova-schema/lua/nova_hooks.lua").write_bytes(b"return { unrelated = true }\n")
        self.assert_refused_without_writes("beyond the pinned base")

    def test_extra_edit_after_patch_is_rejected_even_if_reverse_check_passes(self):
        self.git(self.shared, "apply", str(self.patch))
        (self.shared / "nova-schema/lua/nova_hooks.lua").write_bytes(b"return { unrelated = true }\n")
        self.assertEqual("", self.git(self.shared, "apply", "--reverse", "--check", str(self.patch)))
        self.assert_refused_without_writes("differs from pinned base")

    def test_different_destination_plugin_is_not_overwritten(self):
        target = self.data / "plugins/keymap-letter-cursor"
        target.mkdir()
        (target / "hook.lua").write_bytes(b"different plugin")
        self.assert_refused_without_writes("Refusing to overwrite")

    def test_installed_data_path_is_rejected(self):
        installed = self.root / "installed/data"
        installed.mkdir(parents=True)
        self.assert_refused_without_writes("Only build checkout paths", data=installed)
        self.assertEqual([], list(installed.iterdir()))

    def test_patch_outside_runtime_lua_is_rejected_without_source_writes(self):
        self.patch.write_bytes(self.patch.read_bytes() +
            b"diff --git a/other.txt b/other.txt\nnew file mode 100644\n--- /dev/null\n"
            b"+++ b/other.txt\n@@ -0,0 +1 @@\n+out of scope\n")
        self.assert_refused_without_writes("only add/change runtime Lua")
        self.assertFalse((self.shared / "other.txt").exists())

    def test_unknown_carrier_lua_is_rejected(self):
        (self.data / "lua/obsolete.lua").write_bytes(b"unexpected runtime")
        self.assert_refused_without_writes("Unexpected carrier Lua")

    def test_changed_staged_runtime_is_not_silently_overwritten(self):
        self.stage()
        path = self.data / "lua/nova_navigation.lua"
        path.write_bytes(b"changed after staging")
        with self.assertRaisesRegex(ValueError, "Staged runtime/source changed"):
            self.stage()
        self.assertEqual(b"changed after staging", path.read_bytes())

    def test_crlf_manifest_is_valid_without_rewriting_it(self):
        self.write_manifest("\r\n")
        before = (self.plugin / "manifest.yaml").read_bytes()
        self.stage()
        self.assertEqual(before, (self.data / "plugins/keymap-letter-cursor/manifest.yaml").read_bytes())


if __name__ == "__main__":
    unittest.main(verbosity=2)
