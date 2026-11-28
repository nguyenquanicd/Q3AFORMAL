#!/usr/bin/env python3
"""Check every assertion and cover emitted for an FPV-enabled Ibex project."""

import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time


def run(executable, *args):
    start = time.monotonic()
    result = subprocess.run([executable, *map(str, args)], capture_output=True, encoding="utf-8",
                            errors="replace", check=False)
    return result, round(time.monotonic() - start, 3)


def digest(path):
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()


def lock_report(report):
    if os.name == "nt":
        import msvcrt

        # Lock beyond the report so Windows readers can inspect flushed rows.
        descriptor = report.fileno()
        position = os.lseek(descriptor, 0, os.SEEK_CUR)
        try:
            os.lseek(descriptor, 1 << 40, os.SEEK_SET)
            msvcrt.locking(descriptor, msvcrt.LK_NBLCK, 1)
        finally:
            os.lseek(descriptor, position, os.SEEK_SET)
    else:
        import fcntl

        fcntl.flock(report.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)


def result_record(process, elapsed):
    try:
        data = json.loads(process.stdout)
    except ValueError:
        return {"status": "INVALID_OUTPUT", "exit_code": process.returncode,
                "seconds": elapsed, "stderr": process.stderr, "stdout": process.stdout[:2048]}
    trace = data.pop("trace", None)
    data.pop("signals", None)
    if trace:
        data["reset_trace"] = {reset: [frame[reset] for frame in trace]
                               for reset in data.get("binary_async_reset_inputs", [])}
    data["process_exit_code"] = process.returncode
    data["seconds"] = elapsed
    if process.stderr:
        data["stderr"] = process.stderr
    return data


def qualify(args, prop, temporary):
    evidence = Path(temporary) / "evidence"
    options = (args.project, "--property", prop["name"], "--evidence-dir", evidence, "--steps", args.steps,
               "--assume-binary-async-reset", "--timeout-ms", args.timeout_ms, "--memory-mib", args.memory_mib)
    proof = result_record(*run(args.executable, "dev-prove-four-state", *options, "--save-witness"))
    record = {"name": prop["name"], "kind": prop["kind"], "proof": proof, "checked": False}
    if not evidence.is_dir():
        return record
    verification = result_record(*run(args.executable, "dev-verify-four-state", *options))
    record["verification"] = verification
    if proof["status"] in ("COVERED", "COUNTEREXAMPLE"):
        record["checked"] = (verification["status"] == proof["status"] and
                             verification.get("source_replayed") is True and
                             verification.get("witness_sha256") == proof.get("witness_sha256"))
    elif proof["status"] in ("BOUNDED_PASS", "NOT_FOUND_WITHIN_BOUND"):
        kind = "cover" if prop["kind"] == "cover" else "sva"
        checker, elapsed = run(args.checker, "--check-drat", evidence / "query.cnf", evidence / "proof.q3adrat",
                               "--model-sha256", proof["proof_model_sha256"],
                               "--query-kind", "four-state-sampled-" + kind)
        record["standalone"] = {"exit_code": checker.returncode, "seconds": elapsed,
                                "stdout": checker.stdout, "stderr": checker.stderr,
                                "cnf_bytes": (evidence / "query.cnf").stat().st_size}
        record["checked"] = (verification["status"] == "REVALIDATED" and checker.returncode == 0 and
                             verification.get("query_sha256") == proof.get("query_sha256") and
                             "Q3A_PROOF_CHECK ACCEPTED" in checker.stdout)
    return record


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project", required=True, type=lambda value: Path(value).resolve())
    parser.add_argument("--executable", required=True, type=lambda value: Path(value).resolve())
    parser.add_argument("--checker", required=True, type=lambda value: Path(value).resolve())
    parser.add_argument("--output", required=True, type=lambda value: Path(value).resolve())
    parser.add_argument("--steps", type=int, default=3)
    parser.add_argument("--timeout-ms", type=int, default=30000)
    parser.add_argument("--memory-mib", type=int, default=1024)
    parser.add_argument("--property", action="append", help="check a named property, repeatable")
    parser.add_argument("--resume", action="store_true", help="continue an interrupted report with identical inputs")
    args = parser.parse_args()
    text = args.project.read_text(encoding="utf-8-sig")
    if not any(line.split() == ["define", "FPV_ON", "1"] for line in text.splitlines()):
        parser.error("expected an Ibex project with 'define FPV_ON 1'")
    lowered, _ = run(args.executable, "dev-lower-four-state", args.project)
    if lowered.returncode:
        parser.exit(2, lowered.stderr)
    model = json.loads(lowered.stdout)
    properties = [prop for prop in model["properties"] if prop["kind"] in ("assert", "cover")]
    if not any(prop["name"].startswith("dut.") and prop["kind"] == "assert" for prop in properties):
        parser.error("the Ibex instance must be named 'dut' and emit native assertions")
    if args.property:
        requested = set(args.property)
        missing = requested - {prop["name"] for prop in properties}
        if missing:
            parser.error("unknown properties: " + ", ".join(sorted(missing)))
        properties = [prop for prop in properties if prop["name"] in requested]
    configuration = {"type": "configuration", "source_sha256": model["input_sha256"],
                     "project_sha256": digest(args.project), "executable_sha256": digest(args.executable),
                     "checker_sha256": digest(args.checker), "steps": args.steps, "timeout_ms": args.timeout_ms,
                     "memory_mib": args.memory_mib, "properties": len(properties)}
    if args.property:
        configuration["selected_properties"] = [prop["name"] for prop in properties]
    counts = Counter()
    completed = 0
    with args.output.open("r+" if args.resume else "x+", encoding="utf-8") as report:
        try:
            lock_report(report)
        except OSError as error:
            parser.error(f"cannot lock the qualification report: {error}")
        if args.resume:
            if json.loads(report.readline()) != configuration:
                parser.error("resume report configuration differs from this run")
            for line in report:
                if not line.endswith("\n"):
                    parser.error("resume report ends with a partial record")
                record = json.loads(line)
                if completed == len(properties) or (record.get("name"), record.get("kind")) != (
                    properties[completed]["name"], properties[completed]["kind"]
                ):
                    parser.error("resume report is complete or has an unexpected property inventory")
                counts[record["proof"]["status"], record["checked"]] += 1
                completed += 1
            report.seek(0, os.SEEK_END)

        def emit(record):
            report.write(json.dumps(record, sort_keys=True) + "\n")
            report.flush()

        if not args.resume:
            emit(configuration)
        for prop in properties[completed:]:
            with tempfile.TemporaryDirectory(dir=args.output.parent, prefix="ibex-case-") as temporary:
                record = qualify(args, prop, temporary)
                emit(record)
            counts[record["proof"]["status"], record["checked"]] += 1
        emit({"type": "summary", "counts": [{"status": status, "verified": checked, "count": count}
                                             for (status, checked), count in sorted(counts.items())]})
    return 0 if all(checked for _, checked in counts) else 1


if __name__ == "__main__":
    raise SystemExit(main())
