"""Generate Unix build identities from source bytes and compiler settings."""

from hashlib import sha256
import json
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "prototype/source"
COMPONENTS = {
    "source_manager": SOURCE / "source_manager",
    "frontend": SOURCE / "frontend",
    "elaborator": SOURCE / "elaborator",
    "lowering_sva": SOURCE / "lowering",
    "sat_bit_blaster": SOURCE / "sat",
    "witness_replay": SOURCE / "replay",
    "proof_checker": ROOT / "prototype/checker",
    "result_bundle": SOURCE / "bundle",
    "proof_cache": SOURCE / "cache",
    "explicit_liveness": SOURCE / "liveness",
    "four_state": SOURCE / "four_state",
}


def fingerprint(directory):
    files = sorted(p for p in directory.rglob("*") if p.suffix in {".cpp", ".hpp", ".inc"})
    records = (f"{p.relative_to(ROOT).as_posix()}\t{sha256(p.read_bytes()).hexdigest()}\n" for p in files)
    return sha256("".join(records).encode()).hexdigest()


def git_metadata(build_directory):
    def git(*args, directory=ROOT):
        try:
            result = subprocess.run(["git", "-C", str(directory), *args], check=True,
                                    stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        except (OSError, subprocess.CalledProcessError):
            return None
        return result.stdout.decode("utf-8", errors="replace").strip()

    # An unpacked release source archive must not inherit a surrounding repository.
    if not (ROOT.parent / ".git").exists():
        return "development", "", "null"
    commit = git("rev-parse", "--verify", "HEAD")
    worktree = git("rev-parse", "--show-toplevel")
    if not commit or not worktree or not re.fullmatch(r"(?:[0-9a-f]{40}|[0-9a-f]{64})", commit):
        return "development", "", "null"

    tracked = git("status", "--porcelain", "--untracked-files=no")
    root = Path(worktree).resolve()
    build = build_directory.resolve()
    try:
        relative_build = build.relative_to(root)
    except ValueError:
        relative_build = Path()
    untracked_filters = ["--", "."]
    if relative_build.parts:
        name = relative_build.as_posix()
        # Only a dedicated build directory can be excluded from untracked
        # files. An in-source build may share its path with real new sources.
        tracked_build = git("ls-files", "--", f":(top,literal){name}", directory=root)
        if tracked_build == "":
            untracked_filters.append(f":(top,exclude,literal){name}")
    untracked = git("ls-files", "--others", "--exclude-standard", *untracked_filters, directory=root)
    if tracked or untracked:
        dirty = "true"
    elif tracked is None or untracked is None:
        dirty = "null"
    else:
        dirty = "false"
    tag = git("describe", "--exact-match", "--tags", "HEAD")
    version = tag if tag and re.fullmatch(r"[A-Za-z0-9._+/-]+", tag) else "development"
    return version, commit, dirty


def main():
    output, compiler, configuration = sys.argv[1:]
    components = {f"kComponentHash_{name}": fingerprint(path) for name, path in COMPONENTS.items()}
    version, commit, dirty = git_metadata(Path(configuration).parent)
    values = {"kCompiler": compiler, "kBuildConfiguration": Path(configuration).read_text(),
              "kVersion": version, "kSourceCommit": commit, "kSourceDirty": dirty, **components}
    provenance = sha256((ROOT / "CMakeLists.txt").read_bytes() + Path(__file__).read_bytes()).hexdigest()
    values["kBuildId"] = sha256(json.dumps([provenance, values], sort_keys=True).encode()).hexdigest()
    declarations = "".join(f"inline constexpr char {name}[] = {json.dumps(value)};\n" for name, value in values.items())
    header = Path(output)
    content = "#pragma once\nnamespace q3a::build_info {\n" + declarations + "}\n"
    if not header.exists() or header.read_text(encoding="utf-8") != content:
        header.write_text(content, encoding="utf-8")


if __name__ == "__main__":
    main()
