"""Check an installed package against the core SystemVerilog compatibility probes."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
import platform
import subprocess


PROFILES = {
    "product": "Q3A-P0-R0.9.1",
    "synthesis": "Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT",
}
CLOCK_ANCHOR = "always_ff @(posedge clk) begin sample <= d[0]; end"
PROBES = {
    "packed_alias": (
        "typedef logic [3:0] word_t; word_t x; assign x = d; assign y = x;",
        "y == d",
    ),
    "enum_selection": (
        "typedef enum logic [1:0] {IDLE=2'd0, RUN=2'd2} state_t;\n"
        "state_t s; assign s = d[0] ? RUN : IDLE; assign y = {2'b00,s};",
        "y == (d[0] ? 4'd2 : 4'd0)",
    ),
    "automatic_task": (
        "task automatic invert(input logic [3:0] a, output logic [3:0] b);\n"
        "    b = ~a;\nendtask\nalways_comb begin invert(d,y); end",
        "y == ~d",
    ),
    "combinational_loop": (
        "always_comb begin for (int i=0; i<4; i++) y[i]=~d[i]; end",
        "y == ~d",
    ),
    "clocked_loop": (
        "always_ff @(posedge clk) begin for (int i=0; i<4; i++) y[i] <= d[i]; end",
        "1'b1 |=> y == $past(d)",
    ),
}
SYNTHESIS_PROBES = {
    "automatic_task_packed": (
        "typedef struct packed { logic [3:0] data; } word_t;\n"
        "task automatic invert(input word_t a, output word_t b);\n"
        "    b.data = ~a.data;\nendtask\n"
        "word_t source, result; assign source.data = d;\n"
        "always_comb begin invert(source, result); end\nassign y = result.data;",
        "y == ~d",
    ),
    "fixed_array_foreach": (
        "logic [0:3] ascending; assign ascending = d;\n"
        "always_comb begin foreach (ascending[i]) y[i] = ascending[i]; end",
        "y == {d[0],d[1],d[2],d[3]}",
    ),
    "fixed_loop_jumps": (
        "always_comb begin\n"
        "    y = '0;\n"
        "    for (int i=0; i<4; i++) begin\n"
        "        if (i==1) continue;\n"
        "        y[i]=1'b1;\n"
        "        if (d[i]) break;\n"
        "    end\nend",
        "y == (d[0] ? 4'b0001 : d[2] ? 4'b0101 : 4'b1101)",
    ),
    "compact_symbolic_loop_jumps": (
        "logic [127:0] requests; assign requests = {32{d}};\n"
        "logic found; assign y = {3'b0,found};\n"
        "always_comb begin\n"
        "    found = 1'b0;\n"
        "    for (int i=0; i<128; i++) begin\n"
        "        if (requests[i]) begin found=1'b1; break; end\n"
        "    end\nend",
        "y == {3'b0,(|d)}",
    ),
    "dynamic_packed_loop_read": (
        "logic [0:3][1:0] payload; assign payload = {2'd0,2'd1,2'd2,2'd3};\n"
        "always_comb begin\n"
        "    y = '0;\n"
        "    for (int i=0; i<4; i++) begin\n"
        "        if (d[i]) begin y={2'b0,payload[d[1:0]]}; break; end\n"
        "    end\nend",
        "y == ((|d) ? {2'b0,d[1:0]} : 4'b0)",
    ),
}
INVALID_PROBES = {
    "enum_implicit_assignment": (
        "typedef enum logic {IDLE, RUN} state_t; state_t s;\n"
        "assign s = d[0]; assign y = {3'b0,s};",
        "same enum type",
    ),
    "unassigned_task_output": (
        "task automatic copy(input logic [3:0] a, output logic [3:0] b);\n"
        "    if (a[0]) b = a;\nendtask\nalways_comb begin copy(d,y); end",
        "path without a complete output",
    ),
    "nonterminating_loop": (
        "always_comb begin y='0; for (int i=0; i<4; i=i) y[i]=d[i]; end",
        "repeats a loop value",
    ),
}


def write_text(path, value):
    path.write_text(value, encoding="utf-8", newline="\n")


def run(binary, arguments, log, expected=0):
    try:
        result = subprocess.run([binary, *arguments], cwd=log.parent, capture_output=True,
                                encoding="utf-8", errors="replace", timeout=60)
    except subprocess.TimeoutExpired as error:
        for suffix, partial in ((".stdout", error.stdout), (".stderr", error.stderr)):
            if isinstance(partial, bytes):
                partial = partial.decode("utf-8", errors="replace")
            write_text(log.with_suffix(suffix), partial or "")
        raise RuntimeError(f"{log.parent.name}/{log.name} timed out after {error.timeout} seconds") from error
    write_text(log.with_suffix(".stdout"), result.stdout)
    write_text(log.with_suffix(".stderr"), result.stderr)
    if result.returncode != expected:
        raise RuntimeError(f"{log}: expected exit {expected}, got {result.returncode}\n"
                           f"{result.stdout}{result.stderr}")
    return result


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def qualify_probe(source, checker, root, mode, name, body, prop, diagnostic=None, encoding=None):
    work = root / mode / name
    work.mkdir(parents=True)
    rtl = work / "probe.sv"
    project = work / "probe.q3a"
    write_text(rtl, "module probe(input logic clk, input logic [3:0] d,\n"
                    "             output logic [3:0] y, output logic sample);\n"
                    f"{CLOCK_ANCHOR}\n{body}\n"
                    f"p_eq: assert property (@(posedge clk) {prop});\nendmodule\n")
    manifest = 'Q3AFORMAL_PROJECT 2\ntop probe\nsource systemverilog "probe.sv"\n'
    manifest += f"option profile {PROFILES[mode]}\n"
    if encoding:
        manifest += f"option event_cnf {encoding}\n"
    write_text(project, manifest)
    if mode == "product":
        prove = ["prove", project, "--engine", "pdr", "--property", "p_eq", "--evidence-dir", "proof"]
        verify = "verify-pdr"
    else:
        prove = ["dev-prove-events", project, "--property", "p_eq", "--output-dir", "proof"]
        verify = "dev-verify-event-proof"
    result = run(source, [*prove, "--max-depth", "16"],
                 work / "prove", expected=2 if diagnostic else 0)
    report = json.loads(result.stdout)
    record = {"profile": PROFILES[mode], "probe": name, "status": report["status"],
              "rtl_sha256": sha256(rtl.read_bytes()).hexdigest(),
              "manifest_sha256": sha256(project.read_bytes()).hexdigest()}
    if encoding:
        require(report.get("cnf_encoding") == encoding, f"{work}: unexpected encoding: {report}")
        record["cnf_encoding"] = encoding
    if diagnostic:
        require(report["status"] in {"REJECTED", "SETUP_ERROR", "UNSUPPORTED"} and
                diagnostic in result.stderr and "probe.sv:" in result.stderr,
                f"{work}: expected a source-located diagnostic for {diagnostic}\n{result.stderr}")
        return record

    require(report["status"] == "PROVEN", f"{work}: unexpected proof status: {report}")
    verified = run(source, [verify, project, "--property", "p_eq", "--evidence-dir", "proof"],
                   work / "revalidate")
    if mode == "product":
        require("Q3A_PDR_CERTIFICATE VERIFIED" in verified.stdout, f"{work}: certificate not verified")
        model = (work / "proof/invariant.txt").read_text(encoding="utf-8").splitlines()[1]
    else:
        checked = json.loads(verified.stdout)
        require(checked["status"] == "PROOF_REVALIDATED", f"{work}: certificate not revalidated")
        model = checked["certificate_model_sha256"]
    obligations = ("initiation", "consecution", "safety")
    for kind in obligations:
        checked = run(checker, ["--check-drat", f"proof/{kind}.cnf", f"proof/{kind}.q3adrat",
                                "--model-sha256", model, "--query-kind", f"pdr-{kind}"],
                      work / kind)
        require("Q3A_PROOF_CHECK ACCEPTED" in checked.stdout, f"{work}: {kind} not accepted")
    return dict(record, certificate_model_sha256=model, standalone_obligations=list(obligations))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("installation", type=Path)
    parser.add_argument("evidence", type=Path, help="New directory for proof certificates and logs")
    args = parser.parse_args()
    suffix = ".exe" if platform.system() == "Windows" else ""
    binaries = args.installation.resolve() / "prototype/bin"
    source = binaries / f"q3aformal-sourcecheck{suffix}"
    checker = binaries / f"q3aformal-proofcheck{suffix}"
    evidence = args.evidence.resolve()
    evidence.mkdir(parents=True)
    identity = json.loads(run(source, ["--version"], evidence / "version").stdout)
    records = []
    for mode in PROFILES:
        probes = PROBES | SYNTHESIS_PROBES if mode == "synthesis" else PROBES
        for name, (body, prop) in probes.items():
            records.append(qualify_probe(source, checker, evidence, mode, name, body, prop))
        for name, (body, diagnostic) in INVALID_PROBES.items():
            records.append(qualify_probe(source, checker, evidence, mode, name, body, "y == d", diagnostic))
    read_probe = SYNTHESIS_PROBES["dynamic_packed_loop_read"]
    records.append(qualify_probe(source, checker, evidence, "synthesis", "dynamic_packed_loop_read_v5",
                                 *read_probe, encoding="compact-v5"))
    write_text(evidence / "verdict.json", json.dumps({
        "status": "PASS", "platform": platform.system(), "architecture": platform.machine(),
        "build": identity, "cases": records,
    }, indent=2) + "\n")
    print(f"RTL package qualification passed for {len(records)} cases. See {evidence / 'verdict.json'}")


if __name__ == "__main__":
    main()
