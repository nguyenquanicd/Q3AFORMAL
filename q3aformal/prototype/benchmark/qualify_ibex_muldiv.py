#!/usr/bin/env python3
"""Replay the Ibex RV32M instruction matrix and check the architectural results."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import subprocess
import tempfile

from qualify_ibex_four_state import digest


MASK = (1 << 32) - 1
STEPS = 64
OPERATIONS = ("MUL", "MULH", "MULHSU", "MULHU", "DIV", "DIVU", "REM", "REMU")
CONFIGURATIONS = ("Slow", "Fast", "SingleCycle")
VECTORS = (
    ("mul-wrap", "MUL", 0x80000003, 0xFFFFFFF9),
    ("mulh-signed", "MULH", -0x70000007, 0x70001234),
    ("mulhsu-mixed", "MULHSU", -7, 0xFF000123),
    ("mulhu-high", "MULHU", 0xFEDCBA98, 0xFFFFFFFB),
    ("div-signed", "DIV", -73, 7),
    ("divu-high", "DIVU", 0xFEDCBA98, 0x101),
    ("rem-signed", "REM", -73, 7),
    ("remu-high", "REMU", 0xFEDCBA98, 0x101),
    ("div-negative-divisor", "DIV", 73, -7),
    ("rem-negative-divisor", "REM", 73, -7),
    ("div-overflow", "DIV", -0x80000000, -1),
    ("rem-overflow", "REM", -0x80000000, -1),
    ("div-zero", "DIV", -0x80000000, 0),
    ("divu-zero", "DIVU", 0xFEDCBA98, 0),
    ("rem-zero", "REM", -73, 0),
    ("remu-zero", "REMU", 0xFEDCBA98, 0),
)


def signed(word):
    return word - (1 << 32) if word & (1 << 31) else word


def rv32m(op, a, b):
    a &= MASK
    b &= MASK
    if op == "MUL":
        return a * b & MASK
    if op.startswith("MULH"):
        left = a if op == "MULHU" else signed(a)
        right = signed(b) if op == "MULH" else b
        return (left * right >> 32) & MASK
    if b == 0:
        return a if op.startswith("REM") else MASK
    if op in ("DIV", "REM"):
        a, b = signed(a), signed(b)
    quotient = abs(a) // abs(b)
    if (a < 0) != (b < 0):
        quotient = -quotient
    return (a - quotient * b if op.startswith("REM") else quotient) & MASK


def write_stimulus(model, path):
    inputs = [item for item in model["signals"]
              if item["role"] == "input" and item["name"] not in model["clocks"]]
    values = {"boot_addr_i": 0x80000000, "fetch_enable_i": 5}

    def row(sample):
        values["rst_ni"] = int(sample > 0)
        return "".join(f'{values.get(item["name"], 0):0{item["width"]}b}' for item in inputs)

    path.write_bytes(("Q3A_FOUR_STATE_STIMULUS_1\n" +
                      "\n".join(row(sample) for sample in range(STEPS + 1)) + "\n").encode("ascii"))


def qualify(args, template, config, case, mutation=False):
    name, op, a, b = case
    if mutation:
        name += "-wrong-expected"
    expected = rv32m(op, a, b)
    supplied_expected = expected ^ 1 if mutation else expected
    # OP with funct7=1, rs2=x2, rs1=x1, rd=x3.
    instruction = 0x022081B3 | (OPERATIONS.index(op) << 12)
    data = dict(case=name, configuration=config, opcode=op, left=a & MASK, right=b & MASK,
                expected=expected, monitor_expected=supplied_expected, checked=False)
    work = args.output / (config.lower() + "-" + name)
    work.mkdir()
    definitions = dict(INSN=instruction, LEFT=a & MASK, RIGHT=b & MASK, EXPECTED=supplied_expected)
    manifest = None
    try:
        with tempfile.NamedTemporaryFile(
            mode="w", encoding="utf-8", newline="\n", prefix="q3a-muldiv-",
            suffix=".q3a", dir=args.project.parent, delete=False,
        ) as project:
            manifest = Path(project.name)
            project.write(template + f"\nparameter RV32M ibex_pkg::RV32M{config}\n")
            for field, value in definitions.items():
                project.write(f"define Q3A_MULDIV_{field} 32'h{value:08x}\n")
        (work / "project.q3a").write_bytes(manifest.read_bytes())
        lowered = subprocess.run(
            [args.executable, "dev-lower-four-state", manifest],
            capture_output=True, encoding="utf-8", errors="replace", timeout=60, check=True,
        )
        stimulus = work / "inputs.q3astimulus"
        write_stimulus(json.loads(lowered.stdout), stimulus)
        waveform = work / "trace.vcd"
        replay = subprocess.run(
            [args.executable, "dev-replay-four-state", manifest, "--property", "c_muldiv_completed",
             "--stimulus", stimulus, "--steps", str(STEPS), "--assume-binary-async-reset",
             "--check-assertions", "--vcd", waveform, "--timeout-ms", "45000", "--memory-mib", "1024"],
            capture_output=True, encoding="utf-8", errors="replace", timeout=60,
        )
        (work / "replay.json").write_text(replay.stdout, encoding="utf-8")
        result = json.loads(replay.stdout)
        assertions = {item["name"]: item for item in result["assertions"]}
        failures = {name for name, item in assertions.items() if "first_failure_sample" in item}
        status = "TRACE_ASSERTION_FAILURE" if mutation else "TRACE_COVERED"
        cover_status = "TRACE_NO_MATCH" if mutation else "TRACE_COVERED"
        expected_failures = {"p_muldiv_result"} if mutation else set()
        data.update(status=result["status"], cover_status=result["cover_status"],
                    match_sample=result.get("match_sample"),
                    failure_sample=assertions["p_muldiv_result"].get("first_failure_sample"),
                    model_sha256=result["model_sha256"], stimulus_sha256=result["stimulus_sha256"],
                    vcd_sha256=result["vcd_sha256"], native_assertions=sum(n.startswith("dut.") for n in assertions),
                    completed_native_assertions=sum(n.startswith("dut.") and item["checked_obligations"] > 0
                                                    for n, item in assertions.items()),
                    assertion_failures=sorted(failures), diagnostic=replay.stderr.strip())
        data["checked"] = (
            replay.returncode == int(mutation) and result["status"] == status and
            result["cover_status"] == cover_status and failures == expected_failures and
            assertions["p_muldiv_result"]["checked_obligations"] == 1 and
            assertions["p_muldiv_writeback_once"]["checked_obligations"] == 1 and
            bool(data["native_assertions"]) and
            result["vcd_sha256"] == digest(waveform) and result["stimulus_sha256"] == digest(stimulus)
        )
    except (OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
        data["diagnostic"] = getattr(error, "stderr", None) or str(error)
    finally:
        if manifest is not None:
            manifest.unlink(missing_ok=True)
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=lambda value: Path(value).resolve())
    parser.add_argument("project", type=lambda value: Path(value).resolve())
    parser.add_argument("output", type=lambda value: Path(value).resolve())
    parser.add_argument("--workers", type=int, default=2)
    args = parser.parse_args()
    if args.workers < 1:
        parser.error("--workers must be positive")
    template = args.project.read_text(encoding="utf-8-sig")
    template = "\n".join(line for line in template.splitlines()
                         if line.split()[:2] != ["parameter", "RV32M"])
    args.output.mkdir(parents=True)
    jobs = [(config, case, False) for config in CONFIGURATIONS for case in VECTORS]
    jobs += [(config, VECTORS[4], True) for config in CONFIGURATIONS]
    with ThreadPoolExecutor(args.workers) as pool:
        rows = list(pool.map(lambda job: qualify(args, template, *job), jobs))
    result = dict(executable_sha256=digest(args.executable), template_sha256=digest(args.project),
                  cases=rows, checked=sum(row["checked"] for row in rows))
    (args.output / "summary.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f'{result["checked"]}/{len(rows)} replay cases verified', flush=True)
    for row in rows:
        if not row["checked"]:
            print(f'{row["configuration"]}/{row["case"]}: {row.get("status", "ERROR")} '
                  f'{row.get("diagnostic", "")}', flush=True)
    return 0 if result["checked"] == len(rows) else 1


if __name__ == "__main__":
    raise SystemExit(main())
