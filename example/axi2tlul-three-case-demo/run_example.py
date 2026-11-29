"""Run, replay and check the three AXI2TLUL release cases."""

import argparse
from datetime import datetime, timezone
from hashlib import sha256
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parent
TOOLS = ROOT / "tools"
SOURCE = TOOLS / "q3aformal-sourcecheck.exe"
CHECKER = TOOLS / "q3aformal-proofcheck.exe"
CASES = {
    "pass": ("axi2tlul-eventmask.q3a", "u_sva.as_tl_a_valid_stable", "PROVEN", None),
    "cover": ("axi2tlul-write-error-lineage-distinct-ids.q3a",
              "u_sva.c_distinct_id_write_b_overtakes_incomplete_older", "COVERED", "16"),
    "fail": ("axi2tlul-reset-and-d-response.q3a",
             "as_literal_reset_clears_written_storage", "FAIL", "14"),
}


def checked_run(executable, args, log=None):
    result = subprocess.run([str(executable), *map(str, args)], cwd=ROOT,
                            capture_output=True, encoding="utf-8", timeout=120)
    if log is not None:
        log.with_suffix(".stdout").write_text(result.stdout, encoding="utf-8")
        log.with_suffix(".stderr").write_text(result.stderr, encoding="utf-8")
    if result.returncode != 0:
        raise RuntimeError(f"{log.name if log else args[0]} exited {result.returncode}: {result.stderr.strip()}")
    return result.stdout


def check_build():
    expected = json.loads((TOOLS / "build.json").read_text(encoding="utf-8"))
    for path in (SOURCE, CHECKER):
        if sha256(path.read_bytes()).hexdigest() != expected["executables_sha256"][path.name]:
            raise RuntimeError(f"Executable SHA-256 mismatch: {path.name}")
    actual = json.loads(checked_run(SOURCE, ("--version",)))
    if actual["build_id"] != expected["build_id"]:
        raise RuntimeError("Q3AFORMAL build ID mismatch")
    return actual["build_id"]


def verify_case(name, artifacts, logs):
    manifest, prop, _, _ = CASES[name]
    args = (manifest, "--property", prop, "--evidence-dir", artifacts)
    command = "dev-verify-event-proof" if name == "pass" else "dev-verify-events"
    verified = json.loads(checked_run(SOURCE, (command, *args), logs / "replay"))
    if name == "pass":
        if verified["status"] != "PROOF_REVALIDATED":
            raise RuntimeError(f"Unexpected proof replay: {verified['status']}")
        model = verified["certificate_model_sha256"]
        for kind in ("initiation", "consecution", "safety"):
            output = checked_run(
                CHECKER, ("--check-drat", artifacts / f"{kind}.cnf",
                          artifacts / f"{kind}.q3adrat", "--model-sha256", model,
                          "--query-kind", f"pdr-{kind}"), logs / kind)
            if "Q3A_PROOF_CHECK ACCEPTED" not in output:
                raise RuntimeError(f"DRAT obligation was not accepted: {kind}")
        return {"replay": verified["status"], "drat_obligations_accepted": 3}
    if verified["status"] != "REVALIDATED" or verified.get("open_assumption") is not False:
        raise RuntimeError(f"Witness did not replay with closed assumptions: {verified['status']}")
    return {"replay": verified["status"], "open_assumption": False, "witness_step": verified["global_step"]}


def run_case(name, output, retained):
    manifest, prop, status, frames = CASES[name]
    logs = output / name
    logs.mkdir()
    artifact_name = "certificate" if name == "pass" else "waveforms"
    artifacts = (ROOT / "evidence" / name if retained else logs) / artifact_name
    if retained:
        verdict = json.loads((artifacts.parent / "result.stdout").read_text(encoding="utf-8"))
    else:
        if frames is None:
            args = ("dev-prove-events", manifest, "--property", prop,
                    "--output-dir", artifacts, "--timeout-ms", "90000")
        else:
            args = ("dev-check-events", manifest, "--property", prop,
                    "--output-dir", artifacts, "--frames", frames, "--timeout-ms", "90000")
        verdict = json.loads(checked_run(SOURCE, args, logs / "result"))
    if verdict["status"] != status or verdict.get("property") != prop:
        raise RuntimeError(f"{name}: expected {status} for {prop}, received {verdict}")
    verified = verify_case(name, artifacts, logs)
    return {"property": prop, "status": status, **verified}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=("test", "pass", "cover", "fail", "verify", "gui-cover", "gui-fail"))
    parser.add_argument("--out", type=Path, help="New output directory (default: a timestamped directory under runs/)")
    args = parser.parse_args()
    build_id = check_build()
    if args.command in ("gui-cover", "gui-fail"):
        name = args.command.removeprefix("gui-")
        manifest, prop, _, _ = CASES[name]
        subprocess.run([SOURCE, "dev-gui-events", manifest, "--property", prop,
                        "--evidence-dir", ROOT / "evidence" / name / "waveforms"], cwd=ROOT, check=True)
        return
    timestamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")
    output = (args.out or (ROOT / "runs" / timestamp)).resolve()
    output.mkdir(parents=True)
    names = CASES if args.command in ("test", "verify") else (args.command,)
    results = {}
    for name in names:
        results[name] = run_case(name, output, retained=args.command == "verify")
        print(name.upper(), results[name]["status"], results[name]["replay"], flush=True)
    summary = {"build_id": build_id, "mode": args.command, "results": results}
    (output / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print(output)


if __name__ == "__main__":
    main()
