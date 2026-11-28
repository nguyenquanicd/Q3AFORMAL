#!/usr/bin/env python3
"""Run independently checked base-operation proofs on the qualified Ibex ALU sources."""

import argparse
import hashlib
import json
import subprocess
from pathlib import Path


SOURCE_HASHES = {
    "ibex_pkg.sv": "8c846decba461d7435a0eb1798eb1ea7203dadb381bc3f9b5bb038ea19118fe0",
    "ibex_alu.sv": "06ce1c3ce30807f715478cf9e3bc279cac1c1cc2fb95d289516169fadcf7b7dc",
}

OPERATIONS = {
    "add": "a+b", "sub": "a-b",
    "xor": "a^b", "or": "a|b", "and": "a&b",
    "sll": "a << b[4:0]", "srl": "a >> b[4:0]", "sra": "expected_shift",
    "eq": "{31'b0, a == b}", "ne": "{31'b0, a != b}",
    "ge": "{31'b0, $signed(a) >= $signed(b)}", "geu": "{31'b0, a >= b}",
    "lt": "{31'b0, $signed(a) < $signed(b)}", "ltu": "{31'b0, a < b}",
    "slt": "{31'b0, $signed(a) < $signed(b)}", "sltu": "{31'b0, a < b}",
}

COVERS = {
    "c_dynamic_sll": "op == ibex_pkg::ALU_SLL && a == 32'h00000001 && "
                     "b == 32'hffffffff && value == 32'h80000000",
    "c_signed_unsigned": "op == ibex_pkg::ALU_SLTU && a == 32'h80000000 && b == 32'd1 && !value[0]",
}

HARNESS = """
module alu_harness(input logic clk, input ibex_pkg::alu_op_e op,
    input logic [31:0] a, b, input logic [31:0] previous[2]);
    logic [31:0] imd[2], value, adder;
    logic [1:0] imd_we;
    logic [33:0] ext;
    logic cmp, eq, sampled;
    ibex_alu dut(.operator_i(OPERATOR), .operand_a_i(a), .operand_b_i(b), .instr_first_cycle_i(1'b1),
        .multdiv_operand_a_i(33'd0), .multdiv_operand_b_i(33'd0), .multdiv_sel_i(1'b0),
        .imd_val_q_i(previous), .imd_val_d_o(imd), .imd_val_we_o(imd_we),
        .adder_result_o(adder), .adder_result_ext_o(ext), .result_o(value),
        .comparison_result_o(cmp), .is_equal_result_o(eq));
    logic [31:0] expected_shift;
    always_comb begin
        expected_shift = a;
        if (b[0]) expected_shift = {expected_shift[31], expected_shift[31:1]};
        if (b[1]) expected_shift = {{2{expected_shift[31]}}, expected_shift[31:2]};
        if (b[2]) expected_shift = {{4{expected_shift[31]}}, expected_shift[31:4]};
        if (b[3]) expected_shift = {{8{expected_shift[31]}}, expected_shift[31:8]};
        if (b[4]) expected_shift = {{16{expected_shift[31]}}, expected_shift[31:16]};
    end
    always_ff @(posedge clk) sampled <= cmp;
"""


def write_project(root, encoding, fixed=None):
    stem = f"fixed_{fixed}" if fixed else "runtime"
    operator = f"ibex_pkg::ALU_{fixed.upper()}" if fixed else "op"
    statements = []
    for name, reference in OPERATIONS.items():
        if fixed and name != fixed:
            continue
        guard = "" if fixed else f"op == ibex_pkg::ALU_{name.upper()} |-> "
        statements.append(f"    p_{name}: assert property (@(posedge clk) {guard}value == ({reference}));")
    if fixed is None:
        for name, predicate in COVERS.items():
            statements.append(f"    {name}: cover property (@(posedge clk) {predicate});")
    rtl = HARNESS.replace("OPERATOR", operator) + "\n".join(statements) + "\nendmodule\n"
    (root / f"{stem}.sv").write_text(rtl, encoding="ascii")
    project = root / f"{stem}.q3a"
    project.write_text(
        'Q3AFORMAL_PROJECT 2\ntop alu_harness\nsource systemverilog "ibex_pkg.sv"\n'
        f'source systemverilog "ibex_alu.sv"\nsource systemverilog "{stem}.sv"\n'
        'define SYNTHESIS 1\noption profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n'
        f'option event_cnf {encoding}\n',
        encoding="ascii",
    )
    return project


def run(root, *args):
    return subprocess.run(args, cwd=root, capture_output=True, text=True, encoding="utf-8", timeout=120)


def claim(root, *args):
    result = run(root, *args)
    try:
        report = json.loads(result.stdout)
    except json.JSONDecodeError as error:
        raise RuntimeError(f"{args[1]} failed with exit code {result.returncode}\n{result.stderr}") from error
    if report.get("exit_code") != result.returncode:
        raise RuntimeError(f"{args[1]} reported a different exit code: {report}")
    return report


def verify_result(args, root, project, prop, evidence, expected, limits):
    command = "dev-verify-event-proof" if expected == "PROOF_REVALIDATED" else "dev-verify-events"
    report = claim(root, args.cli, command, project, "--property", prop, "--evidence-dir", evidence, *limits)
    if report["status"] != expected:
        raise RuntimeError(f"{prop} verification failed: {report}")
    if expected == "PROOF_REVALIDATED":
        for kind in ("initiation", "consecution", "safety"):
            result = run(root, args.checker, "--check-drat", evidence / f"{kind}.cnf", evidence / f"{kind}.q3adrat",
                         "--model-sha256", report["certificate_model_sha256"], "--query-kind", f"pdr-{kind}")
            if result.returncode != 0 or "Q3A_PROOF_CHECK ACCEPTED" not in result.stdout:
                raise RuntimeError(f"{prop} {kind} certificate failed: {result.stderr}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rtl-dir", type=Path, required=True)
    parser.add_argument("--cli", type=Path, required=True)
    parser.add_argument("--checker", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True, help="New directory for sources, proof bundles and summary")
    parser.add_argument("--encoding", choices=("compact-v2", "compact-v3"), default="compact-v3")
    args = parser.parse_args()
    args.cli = args.cli.resolve(strict=True)
    args.checker = args.checker.resolve(strict=True)
    root = args.out.resolve()
    sources = {name: (args.rtl_dir / name).read_bytes() for name in SOURCE_HASHES}
    for name, digest in SOURCE_HASHES.items():
        actual = hashlib.sha256(sources[name]).hexdigest()
        if actual != digest:
            parser.error(f"{name} SHA-256 is {actual}, expected {digest}")
    root.mkdir(parents=True)
    for name, contents in sources.items():
        (root / name).write_bytes(contents)

    project = write_project(root, args.encoding)
    limits = ("--timeout-ms", "20000", "--memory-mib", "3072")
    matrix = {"runtime": {}, "fixed": {}, "cover": {}, "stop_detail": {}}
    for name in OPERATIONS:
        prop = f"p_{name}"
        for mode, case in (("runtime", project), ("fixed", None)):
            if mode == "fixed":
                if matrix["runtime"][name] not in {"RESOURCE_LIMIT", "TIMEOUT"}:
                    continue
                case = write_project(root, args.encoding, name)
            evidence = root / f"{mode}-{name}"
            report = claim(root, args.cli, "dev-prove-events", case, "--property", prop,
                           "--output-dir", evidence, *limits)
            status = report["status"]
            if status == "PROVEN":
                verify_result(args, root, case, prop, evidence, "PROOF_REVALIDATED", limits)
            elif status == "FAIL":
                verify_result(args, root, case, prop, evidence, "REVALIDATED", limits)
            matrix[mode][name] = status
            detail = report.get("stop_detail")
            if detail:
                matrix["stop_detail"][f"{mode}-{name}"] = detail
            print(f"{mode} {name}: {status}", flush=True)
    for prop in COVERS:
        evidence = root / prop
        report = claim(root, args.cli, "dev-check-events", project, "--property", prop,
                       "--output-dir", evidence, "--frames", "1", *limits)
        matrix["cover"][prop] = report["status"]
        if report["status"] == "COVERED":
            verify_result(args, root, project, prop, evidence, "REVALIDATED", limits)
        print(f"{prop}: {report['status']}", flush=True)
    (root / "summary.json").write_text(json.dumps(matrix, indent=2) + "\n", encoding="ascii")
    all_runtime = all(status == "PROVEN" for status in matrix["runtime"].values())
    all_covers = all(status == "COVERED" for status in matrix["cover"].values())
    return 0 if all_runtime and all_covers else 1


if __name__ == "__main__":
    raise SystemExit(main())
