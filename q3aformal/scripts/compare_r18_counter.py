#!/usr/bin/env python3
"""Compare matched R18 properties using Q3AFORMAL and SymbiYosys.

Pass the extracted report and a new output directory. Requires SBY with ABC
PDR and SMTBMC with Z3 and Bitwuzla. Use --rooted-bmc-solver z3 to repeat the
original Z3 configuration. Exit 1 indicates at least one gap or disagreement.
"""

import argparse
from dataclasses import dataclass
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess


@dataclass(frozen=True)
class Case:
    name: str
    project: str
    property: str
    mode: str
    expected: str
    initial: str = "unconstrained"
    transitions: int = 0
    event_mask: bool = False


SYNC = "03_initial_state/r3s.q3a"
ASYNC = "03_initial_state/r3.q3a"
ROOTED = "05_bounded_status/r3_rooted.q3a"
CASES = (
    Case("unconstrained", SYNC, "p_range", "prove", "FAIL"),
    Case("zero-initialized", SYNC, "p_range", "prove", "PROVEN", "state-zero"),
    Case("unconstrained-bmc", SYNC, "p_range", "bmc", "FAIL", transitions=3),
    Case("zero-initialized-bmc", SYNC, "p_range", "bmc", "BOUNDED_PASS", "state-zero", 3),
    Case("declaration-initialized", "03_initial_state/r3s_init.q3a", "p_range", "prove", "PROVEN",
         "declaration-zero"),
    Case("async-unconstrained", ASYNC, "p_range", "prove", "FAIL", event_mask=True),
    Case("async-initial-reset", ASYNC, "p_range", "prove", "PROVEN", "initial-reset", event_mask=True),
    Case("rooted-prove", "04_pdr_budget/r3_rooted.q3a", "p_rooted", "prove", "PROVEN", event_mask=True),
    Case("rooted-bmc", ROOTED, "p_rooted", "bmc", "BOUNDED_PASS", transitions=60, event_mask=True),
    Case("next-bmc", ROOTED, "p_next", "bmc", "BOUNDED_PASS", transitions=10, event_mask=True),
    Case("lit-sync", "06_const_multiply/lit_sync.q3a", "c_any", "cover", "COVERED", transitions=3),
    Case("lit-event", "06_const_multiply/lit.q3a", "c_any", "cover", "COVERED",
         transitions=3, event_mask=True),
    *(Case(name, f"02_comb_unpacked_array/{name}.q3a", "p_cov", "cover", "COVERED",
           transitions=4, event_mask=True) for name in ("r2_unpacked", "r2_packed")),
    *(Case(name, f"01_loop_partselect/{name}.q3a", "p_unrelated", "cover", "COVERED",
           transitions=6, event_mask=True)
      for name in (f"sel_{kind}_n{n}" for kind in ("procvar", "shift") for n in (4, 16, 64))),
    *(Case(name, f"01_loop_partselect/{name}.q3a", "p_unrelated", "cover", "COVERED",
           transitions=6, event_mask=True) for name in (f"padder_maxb{n}" for n in (8, 64, 128))),
)

EXCLUDED = {
    "03_initial_state/sby_pdr.sby and sby_kind.sby": (
        "The supplied SBY harness uses async2sync and a reset assumption on a different schedule. "
        "The matched async cases use an explicit free-event mask adapter."
    ),
}

TIMEOUT_SECONDS = 60


def run_logged(command, cwd, log_name, timeout=TIMEOUT_SECONDS + 5):
    env = dict(os.environ, TEMP=str(cwd), TMP=str(cwd), TMPDIR=str(cwd), PYTHONDONTWRITEBYTECODE="1")
    with (cwd / log_name).open("w", encoding="utf-8") as log:
        windows = os.name == "nt"
        process = subprocess.Popen(command, cwd=cwd, env=env, stdout=log, stderr=subprocess.STDOUT,
                                   start_new_session=not windows)
        try:
            return process.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            # SBY launches solver descendants. Stop the case as well as its launcher.
            if windows:
                taskkill = Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32" / "taskkill.exe"
                try:
                    subprocess.run([taskkill, "/PID", str(process.pid), "/T", "/F"],
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=5, check=False)
                except (OSError, subprocess.TimeoutExpired):
                    pass
                if process.poll() is None:
                    process.kill()
            else:
                try:
                    os.killpg(process.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
            process.wait()
            log.write(f"\nComparison runner timed out after {timeout} seconds.\n")
            return None


def read_q3a_result(log):
    for line in reversed(log.read_text(encoding="utf-8", errors="replace").splitlines()):
        if line.startswith("{"):
            try:
                result = json.loads(line)
            except json.JSONDecodeError:
                continue
            if isinstance(result, dict) and isinstance(result.get("status"), str):
                return result
    return {}


def replace_once(source, pattern, replacement, description):
    result, count = re.subn(pattern, replacement, source)
    if count != 1:
        raise ValueError(f"expected exactly one {description}, found {count}")
    return result


def manifest_sources(fixture):
    manifest = fixture.read_text(encoding="utf-8").rstrip() + "\n"
    directives = (
        r"Q3AFORMAL_PROJECT 2", r"top [a-zA-Z_]\w*", r'source systemverilog "src/[a-zA-Z_]\w*\.sv"',
        r"parameter [a-zA-Z_]\w* -?\d+", r"option profile (?:Q3A-P0-R0\.10|Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT)",
    )
    rows = [line for line in manifest.splitlines() if line.strip() and not line.lstrip().startswith("#")]
    if any(not any(re.fullmatch(pattern, line) for pattern in directives) for line in rows):
        raise ValueError(f"unmatched semantic directive in {fixture.name}")
    if not rows or rows[0] != "Q3AFORMAL_PROJECT 2" or rows.count("Q3AFORMAL_PROJECT 2") != 1 or (
        sum(row.startswith("option profile ") for row in rows) != 1
    ):
        raise ValueError(f"unsupported fixture manifest {fixture.name}")
    tops = re.findall(r"(?m)^top ([a-zA-Z_]\w*)$", manifest)
    paths = re.findall(r'(?m)^source systemverilog "(src/[a-zA-Z_]\w*\.sv)"$', manifest)
    parameters = re.findall(r"(?m)^parameter ([a-zA-Z_]\w*) (-?\d+)$", manifest)
    if len(tops) != 1 or not paths or len(set(paths)) != len(paths) or (
        len({name for name, _ in parameters}) != len(parameters)
    ):
        raise ValueError(f"unsupported fixture manifest {fixture.name}")
    sources = {Path(path).name: (fixture.parent / path).read_text(encoding="utf-8") for path in paths}
    return manifest, tops[0], parameters, sources


def reference_sources(case, top, sources):
    # One SBY transition corresponds to one sample for single-clock RTL or
    # one global tick for Event Mask. A combinational formal check avoids
    # adding a sampled-$check register, so both check the same states 0..N.
    reference = sources.copy()
    matches = [name for name, text in sources.items() if re.search(rf"(?m)^\s*module {top}\b", text)]
    if len(matches) != 1:
        raise ValueError(f"expected unique source for top {top}")
    top_file = matches[0]
    top_source = sources[top_file]
    if case.initial == "declaration-zero" and not re.search(r"\bcnt\s*=\s*'0\s*;", top_source):
        raise ValueError("missing archived declaration initializer")
    if top == "r3_rooted_top":
        return rooted_reference(case, top_file, sources)
    predicate = "cover" if case.mode == "cover" else "assert"
    guard = r"\s+disable iff \(!rst_n\)" if case.event_mask else ""
    pattern = rf"(?m)^\s*{case.property}: {predicate} property \(@\(posedge clk\){guard} ([^;\n]+)\);$"
    condition = "if (q3a_clk_edge && rst_n) " if case.event_mask else ""
    top_source = replace_once(top_source, pattern, rf"\n  always @* {condition}{predicate} (\1);",
                              f"matched {case.property} property")
    injected = ""
    if case.event_mask:
        injected = """
  (* anyseq *) logic q3a_clk_edge;
  logic q3a_reset_previous;
  always @(posedge clk) q3a_reset_previous <= rst_n;
"""
    if case.initial == "initial-reset":
        injected += "  initial assume (!rst_n && q3a_reset_previous);\n"
    elif case.initial == "state-zero":
        injected += "  initial assume (cnt == '0);\n"
    reference[top_file] = replace_once(top_source, r"(?m)^endmodule$", injected + "endmodule", "top endmodule")
    if case.event_mask:
        owner = "mod_counter.sv" if "mod_counter.sv" in reference else top_file
        reference[owner] = replace_once(
            reference[owner], r"always_ff @\(posedge clk or negedge rst_n\)",
            "always @(posedge clk) if (q3a_clk_edge || (q3a_reset_previous && !rst_n))",
            "clocked block with primary active-low async reset",
        )
        if owner != top_file:
            reference[owner] = replace_once(
                reference[owner], r"(input\s+logic\s+clk,)",
                r"\1 input logic q3a_clk_edge, q3a_reset_previous,", "counter clock port",
            )
            reference[top_file] = replace_once(
                reference[top_file], r"(\.clk\(clk\),)",
                r"\1 .q3a_clk_edge(q3a_clk_edge), .q3a_reset_previous(q3a_reset_previous),",
                "counter clock connection",
            )
        if any(re.search(r"@\([^)]*\bnegedge\b|\balways_ff\b", text) for text in reference.values()):
            raise ValueError(f"unsupported extra edge-triggered block in {case.name}")
    return reference


def rooted_reference(case, top_file, sources):
    template = sources[top_file]
    checks = {
        "a_rst_mono": "assume property (@(posedge clk) rl |-> rst_n);",
        "a_rst_pulse": "assume property (@(posedge clk) !ra);",
        "p_range": "assert property (@(posedge clk) disable iff (!rst_n) cnt < W'(MAX));",
        "p_rooted": "assert property (@(posedge clk)\n      (!rst_n ##1 !rst_n ##[0:32] rst_n) |-> (cnt < W'(MAX)));",
        "p_next": "assert property (@(posedge clk) disable iff (!rst_n) (en && cnt == 16'd5) |=> cnt == 16'd6);",
    }
    for label, check in checks.items():
        pattern = rf"(?m)^\s*{label}:\s*{re.escape(check)}$"
        template = replace_once(template, pattern, "", f"archived {label}")
    reference = sources.copy()
    reference[top_file] = template
    for name, text in reference.items():
        text = replace_once(text, r"always_ff @\(posedge clk or negedge rst_n\)",
            "always @(posedge clk) if (q3a_clk_edge || (q3a_reset_previous && !rst_n))", "reset assertion block")
        if name == top_file:
            text = replace_once(text, r"always_ff @\(posedge clk or posedge rst_n\)",
                "always @(posedge clk) if (q3a_clk_edge || (!q3a_reset_previous && rst_n))", "reset release block")
        reference[name] = text
    reference["mod_counter.sv"] = replace_once(reference["mod_counter.sv"], r"(input\s+logic\s+clk,)",
        r"\1 input logic q3a_clk_edge, q3a_reset_previous,", "counter clock port")
    template = replace_once(reference[top_file], r"(\.clk\(clk\),)",
        r"\1 .q3a_clk_edge(q3a_clk_edge), .q3a_reset_previous(q3a_reset_previous),", "counter clock connection")
    shared = """
  (* anyseq *) logic q3a_clk_edge;
  logic q3a_reset_previous;
  always @(posedge clk) q3a_reset_previous <= rst_n;
  always @* if (q3a_clk_edge) begin
    assume (!rl || rst_n);
    assume (!ra);
  end
"""
    if case.property == "p_rooted":
        # Offset zero requires a simultaneous low and high reset and is
        # impossible. The history holds completions on sampled offsets 1..32.
        monitor = """
  logic q3a_prev_low = 0;
  logic [31:0] q3a_sampled_pairs = 0;
  always @(posedge clk) if (q3a_clk_edge) begin
    q3a_prev_low <= !rst_n;
    q3a_sampled_pairs <= {q3a_sampled_pairs[30:0], q3a_prev_low && !rst_n};
  end
  always @* if (q3a_clk_edge && rst_n && |q3a_sampled_pairs) assert (cnt < W'(MAX));
"""
    else:
        # A reset between samples aborts the outstanding next-sample attempt.
        monitor = """
  logic q3a_pending = 0;
  always @(posedge clk) begin
    if (!rst_n) q3a_pending <= 0;
    else if (q3a_clk_edge) q3a_pending <= en && cnt == 16'd5;
  end
  always @* if (q3a_clk_edge && rst_n && q3a_pending) assert (cnt == 16'd6);
"""
    reference[top_file] = replace_once(template, r"(?m)^endmodule$", shared + monitor + "endmodule", "top endmodule")
    return reference


def write_case(case_dir, report, case, rooted_bmc_solver="bitwuzla"):
    manifest, top, parameters, sources = manifest_sources(report / case.project)
    profile = "Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT" if case.event_mask else "Q3A-P0-R0.10"
    if f"option profile {profile}" not in manifest.splitlines():
        raise ValueError(f"unexpected semantic profile in {case.project}")
    reference = reference_sources(case, top, sources)
    if any(re.search(r"\b(?:assert|assume|cover)\s+property\b", text) for text in reference.values()):
        raise ValueError(f"unmatched concurrent property in reference for {case.name}")
    case_dir.mkdir()
    for directory, files in (("src", sources), ("ref", reference)):
        folder = case_dir / directory
        folder.mkdir()
        for name, text in files.items():
            (folder / name).write_text(text, encoding="utf-8")
    if case.initial == "state-zero":
        manifest += "initial cnt 0\n"
    elif case.initial == "initial-reset":
        manifest += "initial_reset rst_n active_low\n"
    (case_dir / "case.q3a").write_text(manifest, encoding="utf-8")
    bounded = case.mode != "prove"
    depth = f"depth {case.transitions + 1}\n" if bounded else ""
    engine = "smtbmc z3" if bounded else "abc pdr"
    if case.name == "rooted-bmc":
        engine = f"smtbmc {rooted_bmc_solver}"
    overrides = "".join(f"chparam -set {name} {value} {top}\n" for name, value in parameters)
    paths = " ".join(reference)
    entries = "".join(f"ref/{name}\n" for name in reference)
    (case_dir / "counter.sby").write_text(
        f"[options]\nmode {case.mode}\n{depth}timeout {TIMEOUT_SECONDS}\n\n[engines]\n{engine}\n\n"
        f"[script]\nread_verilog -formal -sv {paths}\n{overrides}prep -top {top}\n\n[files]\n{entries}",
        encoding="utf-8",
    )
    return engine


def q3a_command(q3a, case, rooted_bmc_seed=None):
    if case.event_mask:
        command = ["dev-prove-events" if case.mode == "prove" else "dev-check-events", "case.q3a",
                   "--property", case.property, "--output-dir", "q3a-evidence"]
    else:
        command = ["prove", "case.q3a", "--engine", "pdr" if case.mode == "prove" else "bmc",
                   "--property", case.property]
        if case.mode == "prove":
            command += ["--evidence-dir", "q3a-proof"]
    if case.mode != "prove":
        command += ["--frames", str(case.transitions)]
    if not case.event_mask:
        command += ["--bundle-dir", "q3a-witness"]
    if case.name == "rooted-bmc":
        command += ["--search", "incremental"]
        if rooted_bmc_seed is not None:
            command += ["--seed-invariant", str(rooted_bmc_seed)]
    return [q3a, *command, "--timeout-ms", str(TIMEOUT_SECONDS * 1000)]


def normalize_q3a(mode, status, exit_code, bounded_status=None):
    if mode == "prove" and exit_code == 0 and status in {"PROVEN", "FAIL"}:
        return status
    if mode == "bmc":
        if exit_code == 0 and status in {"FAIL", "BOUNDED_FAIL"}:
            return "FAIL"
        if exit_code in (1, 4) and (status == "BOUNDED_PASS" or bounded_status == "BOUNDED_PASS"):
            return "BOUNDED_PASS"
    if mode == "cover":
        if exit_code == 0 and status == "COVERED":
            return status
        if exit_code == 1 and status in {"BOUNDED_COMPLETE", "BOUNDED_COVER_MISS"}:
            return "COVER_MISS"
    return None


def normalize_sby(mode, status, exit_code):
    if (status, exit_code) == ("PASS", 0):
        return {"prove": "PROVEN", "bmc": "BOUNDED_PASS", "cover": "COVERED"}[mode]
    if (status, exit_code) == ("FAIL", 2):
        return "COVER_MISS" if mode == "cover" else "FAIL"
    return None


def compare_case(q3a, sby, case_dir, report, case, rooted_bmc_solver, rooted_bmc_seed=None):
    sby_engine = write_case(case_dir, report, case, rooted_bmc_solver)
    q3a_exit = run_logged(q3a_command(q3a, case, rooted_bmc_seed), case_dir, "q3a.log")
    sby_exit = run_logged([sby, "-d", "sby-proof", "counter.sby"], case_dir, "sby.log")
    q3a_report = read_q3a_result(case_dir / "q3a.log")
    q3a_status = "TIMEOUT" if q3a_exit is None else q3a_report.get("status", "NO_STATUS")
    status_file = case_dir / "sby-proof/status"
    sby_status = "TIMEOUT" if sby_exit is None else "NO_STATUS"
    if sby_exit is not None and status_file.is_file():
        fields = status_file.read_text(encoding="utf-8").split()
        if fields:
            sby_status = fields[0]

    q3a_result = normalize_q3a(case.mode, q3a_status, q3a_exit, q3a_report.get("bounded_status"))
    sby_result = normalize_sby(case.mode, sby_status, sby_exit)
    diagnostics = q3a_report.get("diagnostics", [])
    seed = q3a_report.get("invariant_seed", {})
    if q3a_result == case.expected and sby_result == case.expected:
        if case.name == "rooted-bmc" and rooted_bmc_seed is not None and seed.get("status") != "ACCEPTED":
            comparison = "SEED_GAP"
        else:
            comparison = "MATCH"
    elif q3a_result is not None and sby_result is not None:
        comparison = "DISAGREEMENT" if q3a_result != sby_result else "UNEXPECTED"
    elif q3a_exit == 2 and sby_result is not None and any(
        isinstance(item, dict) and item.get("code") in {
            "Q3A_PARSE_ERROR", "Q3A_LEX_ERROR", "Q3A_ELABORATION_ERROR", "Q3A_LOWERING_ERROR"
        } for item in diagnostics
    ):
        comparison = "FRONTEND_GAP"
    elif "PROVEN" in (q3a_result, sby_result):
        comparison = "PROOF_GAP"
    elif q3a_result is not None or sby_result is not None:
        comparison = "RESULT_GAP"
    else:
        comparison = "INCOMPLETE"

    print(f"{case.name}: Q3AFORMAL={q3a_status} ({q3a_exit}), "
          f"SBY={sby_status} ({sby_exit}), expected={case.expected}, {comparison}", flush=True)
    return {
        "case": case.name, "project": case.project, "property": case.property, "mode": case.mode,
        "initial": case.initial, "clock": "free-event-mask" if case.event_mask else "single-clock",
        "transitions": case.transitions if case.mode != "prove" else None,
        "expected": case.expected, "q3a": {"status": q3a_status, "exit_code": q3a_exit,
                                          "result": q3a_result, "diagnostics": diagnostics,
                                          "invariant_seed": seed or None},
        "sby": {"engine": sby_engine, "status": sby_status, "exit_code": sby_exit, "result": sby_result},
        "comparison": comparison,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("report", type=Path, help="extracted q3aformal_issue_r18 directory")
    parser.add_argument("output", type=Path, help="new directory for logs, evidence and summary.json")
    parser.add_argument("--q3aformal", default="q3aformal-sourcecheck", help="Q3AFORMAL executable")
    parser.add_argument("--sby", default="sby", help="SymbiYosys executable")
    parser.add_argument("--rooted-bmc-solver", default="bitwuzla", choices=("bitwuzla", "z3"),
                        help="SMTBMC solver for the 60-transition p_rooted case (default: bitwuzla)")
    parser.add_argument("--rooted-bmc-seed", type=Path,
                        help="previous PDR proof directory for the Q3AFORMAL p_rooted BMC case")
    args = parser.parse_args()
    q3a = shutil.which(args.q3aformal)
    sby = shutil.which(args.sby)
    if not q3a or not sby:
        parser.error("Q3AFORMAL and SymbiYosys executables are required")
    try:
        output = args.output.resolve()
        output.mkdir()
        q3a = Path(q3a).resolve()
        sby = Path(sby).resolve()
        seed = args.rooted_bmc_seed.resolve() if args.rooted_bmc_seed else None
        results = [compare_case(q3a, sby, output / case.name, args.report, case, args.rooted_bmc_solver, seed)
                   for case in CASES]
        (output / "summary.json").write_text(
            json.dumps({"cases": results, "excluded": EXCLUDED}, indent=2) + "\n", encoding="utf-8"
        )
    except (OSError, ValueError) as error:
        parser.error(str(error))
    return 0 if all(result["comparison"] == "MATCH" for result in results) else 1


if __name__ == "__main__":
    raise SystemExit(main())
