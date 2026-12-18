"""Check source provenance and exclude generated files in a dedicated build directory."""

import argparse
import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import tempfile


def load_generator():
    file = Path(__file__).resolve().parents[2] / "scripts/linux_build_identity.py"
    spec = importlib.util.spec_from_file_location("q3a_build_identity", file)
    generator = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(generator)
    return generator


def check_git_metadata(generator, temp):
    original = generator.ROOT
    root = temp / "checkout"
    root.mkdir()

    def git(*args):
        return subprocess.run(["git", "-C", root, *args], capture_output=True, text=True,
                              timeout=30, check=True).stdout.strip()

    git("init", "-q")
    source = root / "q3aformal"
    source.mkdir()
    tracked = source / "design.txt"
    tracked.write_text("original\n", encoding="utf-8")
    (root / ".gitignore").write_text("ignored/\n", encoding="utf-8")
    git("add", ".")
    git("-c", "user.name=Q3AFORMAL Test", "-c", "user.email=local@example.invalid",
        "-c", "commit.gpgsign=false", "-c", "core.hooksPath=.git/nohooks",
        "commit", "-qm", "source snapshot")
    git("-c", "tag.gpgSign=false", "tag", "r-test")
    commit = git("rev-parse", "HEAD")
    build = root / "[build] macOS"
    build.mkdir()
    (build / "CMakeCache.txt").write_text("generated\n", encoding="utf-8")
    unrelated = root / "build macOS"
    unrelated.mkdir()
    (unrelated / "new.sv").write_text("new RTL\n", encoding="utf-8")
    try:
        generator.ROOT = source
        assert git("status", "--porcelain"), "fixture must reproduce the original dirty flag"
        assert generator.git_metadata(build) == ("r-test", commit, "true")
        (unrelated / "new.sv").unlink()
        assert generator.git_metadata(build) == ("r-test", commit, "false")
        ignored = root / "ignored"
        ignored.mkdir()
        (ignored / "run.log").write_text("ignored\n", encoding="utf-8")
        assert generator.git_metadata(build) == ("r-test", commit, "false")
        tracked.write_text("modified\n", encoding="utf-8")
        assert generator.git_metadata(build) == ("r-test", commit, "true")
        git("restore", "--", "q3aformal/design.txt")
        (source / "new.sv").write_text("untracked\n", encoding="utf-8")
        assert generator.git_metadata(source) == ("r-test", commit, "true")
        (source / "new.sv").unlink()
        assert generator.git_metadata(temp / "out-of-tree") == ("r-test", commit, "true")
        (build / "CMakeCache.txt").unlink()
        assert generator.git_metadata(temp / "out-of-tree") == ("r-test", commit, "false")

        unpacked_archive = source / "unpacked" / "q3aformal"
        unpacked_archive.mkdir(parents=True)
        generator.ROOT = unpacked_archive
        assert generator.git_metadata(build) == ("development", "", "null")
    finally:
        generator.ROOT = original


def check_binary(generator, binary, build_directory):
    result = subprocess.run([binary, "--version"], capture_output=True, text=True, timeout=30, check=True)
    version = json.loads(result.stdout)
    expected_version, expected_commit, expected_dirty = generator.git_metadata(build_directory)
    assert (version["version"], version["source_commit"], version["source_dirty"]) == (
        expected_version, expected_commit or None, json.loads(expected_dirty)), version


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--build-directory", type=Path)
    args = parser.parse_args()
    if bool(args.binary) != bool(args.build_directory):
        parser.error("--binary and --build-directory must be provided together")
    generator = load_generator()
    if shutil.which("git"):
        with tempfile.TemporaryDirectory(prefix="q3a-identity-") as folder:
            check_git_metadata(generator, Path(folder))
        print("PASS: tags, dirty source, dedicated builds, and archived sources")
    else:
        print("SKIP: Git is unavailable for scratch checkout tests")
    if args.binary:
        check_binary(generator, args.binary.resolve(), args.build_directory.resolve())
        print("PASS: compiled binary reports the checkout identity")
