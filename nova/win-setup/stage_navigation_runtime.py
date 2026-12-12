"""Stage the pinned shared navigation runtime into build output, never installed data."""
import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import stat
import subprocess
import tempfile


SHARED_BASE = "834ce7de64f49086585a72f4ec306c12dda0a91a"
BUILD_REPO = Path(__file__).resolve().parents[2]
PLUGIN_ID = "keymap-letter-cursor"
LUA_PATH = "nova-schema/lua"


def digest(content):
    return hashlib.sha256(content).hexdigest()


def safe_path(path, directory=False):
    path = Path(os.path.abspath(path))
    for part in (path, *path.parents):
        if not part.exists() and not part.is_symlink():
            continue
        info = part.lstat()
        if stat.S_ISLNK(info.st_mode) or getattr(info, "st_file_attributes", 0) & 0x400:
            raise ValueError(f"Links/reparse points are not allowed: {part}")
    info = path.stat()
    if not (stat.S_ISDIR(info.st_mode) if directory else stat.S_ISREG(info.st_mode)):
        raise ValueError(f"Not a regular {'directory' if directory else 'file'}: {path}")
    return path


def files_in(root):
    safe_path(root, directory=True)
    files = {}
    for path in sorted(root.rglob("*")):
        safe_path(path, directory=path.is_dir())
        if path.is_file():
            files[path.relative_to(root).as_posix()] = path.read_bytes()
    return files


def plugin_files(plugin):
    files = files_in(plugin)
    if "manifest.yaml" not in files:
        raise ValueError("Missing plugin manifest.yaml")
    text = files["manifest.yaml"].decode("utf-8-sig").replace("\r\n", "\n")
    for field, value in (("id", PLUGIN_ID), ("type", "hook")):
        if re.findall(rf"^{field}: *([^\r\n]+)$", text, re.M) != [value]:
            raise ValueError(f"Unexpected plugin {field}")
    if len(re.findall(r"^files: *\r?$", text, re.M)) != 1:
        raise ValueError("Expected one plugin files hash mapping")
    hashes = {}
    in_files = False
    for line in text.splitlines():
        if line.rstrip() == "files:":
            in_files = True
            continue
        if not in_files or not line.strip() or line.lstrip().startswith("#"):
            continue
        if not line.startswith(" "):
            in_files = False
            continue
        row = re.fullmatch(r"  ([A-Za-z0-9_. /-]+): *([a-fA-F0-9]{64}) *", line)
        if not row:
            raise ValueError(f"Unsupported plugin hash entry: {line}")
        name, expected = row.groups()
        relative = PurePosixPath(name)
        if (name != relative.as_posix() or relative.is_absolute()
                or any(part in (".", "..") or part.endswith((" ", "."))
                       or re.match(r"^(?i:CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:[.]|$)", part)
                       for part in relative.parts)
                or name in hashes or name == "manifest.yaml"):
            raise ValueError(f"Unsafe/duplicate plugin path: {name}")
        hashes[name] = expected.lower()
    if "hook.lua" not in hashes or set(hashes) != set(files) - {"manifest.yaml"}:
        raise ValueError("Plugin files differ from manifest hash mapping")
    for name, expected in hashes.items():
        if not files[name] or digest(files[name]) != expected:
            raise ValueError(f"Plugin SHA256 mismatch: {name}")
    return files


def git(shared, *args, index=None, check=True):
    env = os.environ.copy()
    if index is not None:
        env["GIT_INDEX_FILE"] = str(index)
    result = subprocess.run(["git", "-C", str(shared), *args], env=env,
                            capture_output=True, text=True, encoding="utf-8")
    if check and result.returncode:
        raise ValueError(f"git {' '.join(args)} failed: {result.stderr.strip()}")
    return result


def tracked_lua(shared, index=None):
    paths = git(shared, "ls-files", "-z", "--", LUA_PATH, index=index).stdout.split("\0")
    return {path for path in paths if path and PurePosixPath(path).parent == PurePosixPath(LUA_PATH)
            and path.endswith(".lua")}


def lua_matches(shared, paths, index=None, base=False):
    actual = {f"{LUA_PATH}/{p.name}" for p in (shared / LUA_PATH).glob("*.lua")}
    args = ["diff", "--no-ext-diff", "--quiet"]
    if base:
        args.append(SHARED_BASE)
    result = git(shared, *args, "--", LUA_PATH, index=index, check=False)
    if result.returncode not in (0, 1):
        raise ValueError(f"Cannot compare shared Lua: {result.stderr.strip()}")
    return actual == paths and result.returncode == 0


def stage(shared, data, plugin, patch):
    repo = safe_path(BUILD_REPO, directory=True)
    shared = safe_path(shared, directory=True)
    data = safe_path(data, directory=True)
    plugin = safe_path(plugin, directory=True)
    patch = safe_path(patch)
    expected_paths = ((shared, repo.parent / "nova-macos"),
                      (data, repo / "output/nova-data"),
                      (plugin, repo / "nova/plugins" / PLUGIN_ID),
                      (patch, repo / "nova/patches/shared-navigation.patch"))
    for actual, expected in expected_paths:
        if actual != expected:
            raise ValueError(f"Only build checkout paths are allowed: {expected} (got {actual})")
    safe_path(data / "lua", directory=True)
    safe_path(data / "plugins", directory=True)
    safe_path(shared / LUA_PATH, directory=True)
    for path in (shared / LUA_PATH).glob("*.lua"):
        safe_path(path)
    if Path(git(shared, "rev-parse", "--show-toplevel").stdout.strip()).resolve() != shared:
        raise ValueError("Shared source must be a checkout root")
    if git(shared, "rev-parse", "HEAD").stdout.strip() != SHARED_BASE:
        raise ValueError(f"Shared checkout must be pinned to {SHARED_BASE}")
    build_commit = git(repo, "rev-parse", "HEAD").stdout.strip()
    patch_content = patch.read_bytes()
    if not patch_content:
        raise ValueError("Missing/empty shared navigation patch")
    package = plugin_files(plugin)
    plugin_target = data / "plugins" / PLUGIN_ID
    if plugin_target.exists() and files_in(plugin_target) != package:
        raise ValueError(f"Refusing to overwrite a different plugin: {plugin_target}")
    receipt_path = data.parent / "navigation-runtime-source.json"
    previous = None
    if receipt_path.exists() or receipt_path.is_symlink():
        previous = json.loads(safe_path(receipt_path).read_text(encoding="utf-8"))

    with tempfile.TemporaryDirectory(prefix="nova-runtime-index-") as temporary:
        index = Path(temporary) / "index"
        patch_snapshot = Path(temporary) / "navigation.patch"
        patch_snapshot.write_bytes(patch_content)
        git(shared, "read-tree", SHARED_BASE, index=index)
        base_lua = tracked_lua(shared, index=index)
        git(shared, "apply", "--cached", "--check", str(patch_snapshot), index=index)
        git(shared, "apply", "--cached", str(patch_snapshot), index=index)
        expected_lua = tracked_lua(shared, index=index)
        entries = git(shared, "ls-files", "--stage", "--", LUA_PATH, index=index).stdout.splitlines()
        if any(not entry.startswith("100644 ") for entry in entries):
            raise ValueError("Shared runtime must contain regular non-executable Lua files")
        changed = git(shared, "diff", "--cached", "--name-only", SHARED_BASE, index=index).stdout.splitlines()
        if (not changed or any(name not in expected_lua for name in changed)
                or not base_lua <= expected_lua or f"{LUA_PATH}/nova_navigation.lua" not in changed):
            raise ValueError("Patch must contain the navigation module and only add/change runtime Lua")
        existing = files_in(data / "lua")
        if any(f"{LUA_PATH}/{name}" not in expected_lua for name in existing):
            raise ValueError("Unexpected carrier Lua; refusing to overwrite this data tree")
        forward = git(shared, "apply", "--check", str(patch_snapshot), check=False)
        if forward.returncode == 0:
            if not lua_matches(shared, base_lua, base=True):
                raise ValueError("Shared Lua has changes beyond the pinned base")
            git(shared, "apply", str(patch_snapshot))
        elif git(shared, "apply", "--reverse", "--check", str(patch_snapshot), check=False).returncode != 0:
            raise ValueError("Shared patch is neither applicable nor already applied")
        if not lua_matches(shared, expected_lua, index=index):
            raise ValueError("Shared Lua differs from pinned base plus navigation patch")
        lua = {PurePosixPath(name).name: safe_path(shared / name).read_bytes()
               for name in sorted(expected_lua)}
        if any(not content for content in lua.values()):
            raise ValueError("Empty shared runtime Lua")
        record = {
            "format": 1,
            "build_checkout": str(repo),
            "build_commit": build_commit,
            "data_directory": str(data),
            "staging_script_sha256": digest(Path(__file__).read_bytes()),
            "shared": {
                "repository": "nova-ime/nova-macos", "checkout": str(shared), "commit": SHARED_BASE,
                "patch": str(patch), "patch_sha256": digest(patch_content),
                "changes": git(shared, "diff", "--cached", "--numstat", SHARED_BASE, index=index).stdout.splitlines(),
                "patched_diff_sha256": digest(git(shared, "diff", "--cached", "--binary", SHARED_BASE,
                                                   index=index).stdout.encode("utf-8")),
            },
            "lua": {f"lua/{name}": digest(content) for name, content in lua.items()},
            "plugin": {"source": str(plugin), "destination": f"plugins/{PLUGIN_ID}",
                       "files": {name: digest(content) for name, content in package.items()}},
        }
    if previous is not None:
        if (any(previous.get(key) != value for key, value in record.items())
                or existing != lua or not plugin_target.exists()):
            raise ValueError("Staged runtime/source changed; use a fresh build data directory")
        return previous
    record["modifications"] = [
        {"path": f"lua/{name}", "before_sha256": digest(existing[name]) if name in existing else None,
         "sha256": digest(content)}
        for name, content in lua.items() if existing.get(name) != content
    ]
    record["modifications"].extend(
        {"path": f"plugins/{PLUGIN_ID}/{name}", "sha256": digest(content)}
        for name, content in package.items() if not plugin_target.exists())
    for name, content in lua.items():
        if existing.get(name) != content:
            (data / "lua" / name).write_bytes(content)
    if not plugin_target.exists():
        plugin_target.mkdir()
        for name, content in package.items():
            target = plugin_target / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(content)
    if files_in(data / "lua") != lua or files_in(plugin_target) != package:
        raise ValueError("Staged runtime copy does not match source")
    receipt_path.write_text(json.dumps(record, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return record


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("shared", "data", "plugin", "patch"):
        parser.add_argument(f"--{name}", required=True, type=Path)
    args = parser.parse_args()
    try:
        record = stage(args.shared, args.data, args.plugin, args.patch)
    except (ValueError, OSError) as error:
        parser.exit(1, f"Runtime staging refused: {error}\n")
    print(json.dumps(record, ensure_ascii=False))


if __name__ == "__main__":
    main()
