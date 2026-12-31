"""Unix command-line regression using the published RTL fixtures."""

from hashlib import sha256
from pathlib import Path
import json
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = Path(sys.argv[1]).resolve()
CHECKER = Path(sys.argv[2]).resolve()
FIXTURES = ROOT / "prototype/benchmark/fixtures/phase2"


def run(*args, cwd, code=0, executable=SOURCE, env=None):
    result = subprocess.run([executable, *args], cwd=cwd, capture_output=True, encoding="utf-8", timeout=60, env=env)
    if result.returncode != code:
        raise AssertionError(f"{args}\nExpected exit {code}, got {result.returncode}\n{result.stdout}\n{result.stderr}")
    return result.stdout


def claim(*args, cwd, code=0, env=None):
    return json.loads(run(*args, cwd=cwd, code=code, env=env))


def baseline(cwd):
    fixtures = cwd / "examples"
    vectors = fixtures / "corpus/source-model-vectors"
    vectors.mkdir(parents=True)
    for name in ("pdr-pipeline", "pdr-cover", "four-state-cover"):
        shutil.copyfile(ROOT / "prototype" / (name + ".q3a"), fixtures / (name + ".q3a"))
        name = name.replace("-", "_") + ".sv"
        shutil.copyfile(ROOT / "prototype/corpus/source-model-vectors" / name, vectors / name)
    project = fixtures / "pdr-pipeline.q3a"
    proof = cwd / "proof"
    assert claim("prove", project, "--evidence-dir", proof, cwd=cwd)["status"] == "PROVEN"
    assert "Q3A_PDR_CERTIFICATE VERIFIED" in run(
        "verify-pdr", project, "--property", "p_safe", "--evidence-dir", proof, cwd=cwd)
    model = (proof / "invariant.txt").read_text().splitlines()[1]
    assert "Q3A_PROOF_CHECK ACCEPTED" in run(
        "--check-drat", proof / "safety.cnf", proof / "safety.q3adrat",
        "--model-sha256", model, "--query-kind", "pdr-safety", cwd=cwd, executable=CHECKER)
    cover = fixtures / "pdr-cover.q3a"
    witness = cwd / "witness"
    assert claim("prove", cover, "--engine", "pdr", "--property", "p_hit", "--evidence-dir",
                 cwd / "unused-proof", "--bundle-dir", witness, cwd=cwd)["status"] == "COVERED"
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run("--verify-bundle", witness, "--require-source-model", cwd=cwd)
    assert "<html" in run("debug", witness, cwd=cwd).lower()
    assert claim("prove", project, "--evidence-dir", cwd / "limited", cwd=cwd, code=1,
                 env=dict(os.environ, Q3A_MEMORY_RESERVE_MIB=str(1 << 30)))["status"] == "RESOURCE_LIMIT"
    cancel = cwd / "cancel"
    cancel.write_text("cancel\n")
    assert claim("prove", project, "--cancel-file", cancel, "--evidence-dir", cwd / "cancelled",
                 cwd=cwd, code=1)["status"] == "CANCELLED"

    four = fixtures / "four-state-cover.q3a"
    saved = cwd / "four-state"
    assert claim("dev-prove-four-state", four, "--property", "c_xz_then_zx", "--evidence-dir", saved,
                 "--steps", "1", cwd=cwd)["status"] == "COVERED"
    vcd = cwd / "four.vcd"
    replay = claim("dev-verify-four-state", four, "--property", "c_xz_then_zx", "--evidence-dir", saved,
                   "--steps", "1", "--vcd", vcd, cwd=cwd)
    assert replay["status"] == "COVERED" and replay["source_replayed"]
    assert claim("trace", "import-vcd", vcd, cwd=cwd)["four_state"]


def subsystem(cwd):
    frozen = json.loads((ROOT / "prototype/benchmark/phase2-subsystem-workloads.json").read_text())
    for filename, expected in frozen["fixture_sha256"].items():
        assert sha256((FIXTURES / filename).read_bytes()).hexdigest() == expected, filename
    workloads = {job["id"]: job for job in frozen["workloads"]}
    project = FIXTURES / "p2_transport_subsystem.q3a"
    for name, job in workloads.items():
        case_dir = cwd / name
        case_dir.mkdir()
        args = [piece.replace("{FIXTURES}", str(FIXTURES)).replace("{OUTPUT}", str(case_dir))
                for piece in job["arguments"]]
        result = claim(*args, cwd=cwd)
        assert result["status"] == job["expected_status"], name
        if name == "monolithic":
            assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
                "--verify-bundle", case_dir / "bundle", "--require-source-model", cwd=cwd)
        if name == "composed":
            reopened = claim("verify-composition", project, "--plan", FIXTURES / "p2_transport_subsystem.q3c",
                             "--evidence-dir", case_dir / "composition", cwd=cwd)
            assert reopened["status"] == "REVALIDATED" and reopened["checked_obligations"] == 9
        if name == "equivalence":
            reopened = claim("verify-equivalence", project, FIXTURES / "p2_transport_encoded.q3a",
                             "--plan", FIXTURES / "p2_transport_equivalence.q3e",
                             "--evidence-dir", case_dir / "equivalence", cwd=cwd)
            assert reopened["status"] == "CERTIFICATE_REVALIDATED"
        if name == "parallel-batch":
            assert result["peak_workers"] == 2
            resume = ["--resume" if arg == "--checkpoint" else arg for arg in args]
            reopened = claim(*resume, cwd=cwd)
            assert reopened["status"] == "COMPLETED" and all(item["reused"] for item in reopened["jobs"])


def project_from(cwd, top, rtl):
    (cwd / f"{top}.sv").write_text(rtl, encoding="utf-8")
    project = cwd / f"{top}.q3a"
    project.write_text(
        f'Q3AFORMAL_PROJECT 2\ntop {top}\nsource systemverilog "{top}.sv"\n', encoding="utf-8")
    return project



def async_reset_event_edges(cwd):
    root = cwd / "async-reset-events"
    root.mkdir()
    project = project_from(root, "reset_edges", """
module reset_edges(input logic clk, rst_n, rst_high, d,
                   output logic low_state, high_state, comma_ff_state, comma_always_state, or_always_state);
    always_ff @(posedge clk or negedge rst_n) begin : reset_low
        if (!rst_n) low_state <= 1'b0;
        else low_state <= d;
    end : reset_low
    always_ff @(posedge clk, negedge rst_n) begin : comma_reset_ff
        if (!rst_n) comma_ff_state <= 1'b0;
        else comma_ff_state <= d;
    end : comma_reset_ff
    always @(posedge clk, negedge rst_n) begin : comma_reset_always
        if (!rst_n) comma_always_state <= 1'b0;
        else comma_always_state <= d;
    end : comma_reset_always
    always @(posedge clk or negedge rst_n) begin : or_reset_always
        if (!rst_n) or_always_state <= 1'b0;
        else or_always_state <= d;
    end : or_reset_always
    always @(posedge clk, posedge rst_high) begin
        if (rst_high) high_state <= 1'b1;
        else high_state <= !d;
    end
    p_keeps_reset: assert property (@(posedge clk)
        (!rst_n && rst_high) |=> (!low_state && !comma_ff_state && !comma_always_state &&
                                 !or_always_state && high_state));
    c_between: cover property (@(posedge clk)
        (rst_n && !rst_high && d && low_state && comma_ff_state && comma_always_state &&
         or_always_state && !high_state)
        ##1 (rst_n && !rst_high && !low_state && !comma_ff_state && !comma_always_state &&
             !or_always_state && high_state));
endmodule
""")
    proof = root / "proof"
    assert claim("dev-prove-events", project, "--property", "p_keeps_reset",
                 "--output-dir", proof, cwd=root)["status"] == "PROVEN"
    verified = claim("dev-verify-event-proof", project, "--property", "p_keeps_reset",
                     "--evidence-dir", proof, cwd=root)
    assert verified["status"] == "PROOF_REVALIDATED"
    for obligation in ("initiation", "consecution", "safety"):
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / f"{obligation}.cnf", proof / f"{obligation}.q3adrat",
            "--model-sha256", verified["certificate_model_sha256"], "--query-kind", f"pdr-{obligation}",
            cwd=root, executable=CHECKER)
    witness = root / "witness"
    result = claim("dev-check-events", project, "--property", "c_between", "--output-dir", witness,
                   "--frames", "4", cwd=root)
    assert result["status"] == "COVERED"
    checked = claim("dev-verify-events", project, "--property", "c_between",
                    "--evidence-dir", witness, cwd=root)
    assert checked["status"] == "REVALIDATED"
    schedule = (witness / "witness.schedule").read_text(encoding="utf-8").splitlines()
    assert {line for line in schedule if line.startswith("reset ")} == {
        f'reset "{state}" "rst_n" negedge'
        for state in ("low_state", "comma_ff_state", "comma_always_state", "or_always_state")
    } | {'reset "high_state" "rst_high" posedge'}
    candidate = int(next(line.split()[1] for line in schedule if line.startswith("candidate ")))
    clock_steps = [line.split()[2] for line in schedule if line.startswith("step ")]
    previous_clock = max(step for step in range(candidate) if clock_steps[step] != "-")
    assert candidate > previous_clock + 1

    baseline = subprocess.run([SOURCE, "--parse-project", project], cwd=root, capture_output=True,
                              encoding="utf-8", timeout=60)
    assert baseline.returncode != 0 and "outside the single positive-edge profile" in baseline.stderr

    bad = project_from(root, "wrong_reset_guard", """
module wrong_reset_guard(input logic clk, rst_n, d, output logic q);
    always_ff @(posedge clk or negedge rst_n)
        if (rst_n) q <= 1'b0; else q <= d;
    p_safe: assert property (@(posedge clk) q);
endmodule
""")
    rejected = subprocess.run([SOURCE, "dev-check-events", bad, "--property", "p_safe",
                               "--output-dir", root / "invalid", "--frames", "1"], cwd=root,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode != 0 and "asynchronous reset edge must match the outer if guard" in rejected.stderr


def interruption_record_diagnostics(cwd):
    root = cwd / "interruption-details"
    root.mkdir()
    path = root / "run.json"
    record = {
        "schema_version": 1, "exit_code": 1, "status": "CANCELLED",
        "elapsed_ms": 8, "build_id": claim("--version", cwd=root)["build_id"],
        "cancellation_stage": "source_loading", "cancellation_cause": "cancel_file",
        "completed_work": [], "properties": [],
    }

    def reopen(expected_code):
        path.write_text(json.dumps(record), encoding="utf-8")
        return subprocess.run([SOURCE, "--verify-bundle", path], cwd=root,
                              capture_output=True, text=True, check=expected_code == 0)

    assert "Q3A_RUN_RECORDED_STATUS CANCELLED" in reopen(0).stdout
    record["stop_detail"] = {"stage": "source_loading", "reason": "cancelled"}
    assert "Q3A_RUN_RECORDED_STATUS CANCELLED" in reopen(0).stdout
    for changed in ({"stage": "bounded_query", "reason": "cancelled"},
                    {"stage": "source_loading", "reason": "wall_time"},
                    {"stage": "source_loading", "reason": "cancelled", "extra": 1}):
        record["stop_detail"] = changed
        rejected = reopen(1)
        assert rejected.returncode == 1 and "stop detail disagrees" in rejected.stderr, rejected
    del record["cancellation_stage"]
    del record["cancellation_cause"]
    record.update(status="TIMEOUT", timeout_ms=5, timeout_stage="source_loading",
                  stop_detail={"stage": "source_loading", "reason": "wall_time"})
    assert "Q3A_RUN_RECORDED_STATUS TIMEOUT" in reopen(0).stdout
    record.update(engine="bmc", source_set_sha256="0" * 64, timeout_stage="bounded_query",
                  completed_work=["project_loaded", "model_elaborated"],
                  properties=[{"name": "p_safe", "status": "TIMEOUT"}],
                  stop_detail={"stage": "bounded_query", "reason": "wall_time"})
    config = {
        "project_manifest_sha256": "0" * 64, "manifest_version": 2,
        "configuration_sha256": "1" * 64, "goal": "safety",
        "transition_count": 60, "search_private_limit_bytes": 1048576,
        "search_physical_reserve_bytes": 0,
    }
    record["resolved_configuration"] = config
    assert "Q3A_RUN_RESOLVED_CONFIGURATION_SHA256" in reopen(0).stdout
    config.update(search_host_private_limit_bytes=2097152,
                  process_peak_resident_memory_bytes=524288,
                  process_peak_resident_memory_measured=True,
                  search_available_memory_source="host")
    assert "Q3A_RUN_RESOLVED_CONFIGURATION_SHA256" in reopen(0).stdout
    config["unexpected"] = 0
    invalid = reopen(1)
    assert invalid.returncode == 1 and "invalid interruption record resolved configuration" in invalid.stderr


def report_2412_clock_memory_and_inspection(cwd):
    root = cwd / "report-2412-clock-memory"
    root.mkdir()
    mux = project_from(root, "mux_clock", """
module mux_clock(input logic clk_func, clk_test, clk_obs, test_en, d, output logic q = 1'b0);
    wire clk_cap = test_en ? clk_test : clk_func;
    always_ff @(posedge clk_cap) q <= d;
    c_sample: cover property (@(posedge clk_obs) q);
endmodule
""")
    profile = "option profile Q3A-EVENT-MASK-R18\n"
    with mux.open("a", encoding="utf-8") as manifest:
        manifest.write(profile)

    for option, status in (("--parse-project", "PARSED"), ("--elaborate-project", "ELABORATED"),
                           ("--lower-project", "LOWERED")):
        assert claim(option, mux, "--json", cwd=root)["status"] == status
    parsed = subprocess.check_output([SOURCE, "--parse-project", mux], cwd=root, text=True)
    elaborated = subprocess.check_output([SOURCE, "--elaborate-project", mux], cwd=root, text=True)
    lowered = subprocess.check_output([SOURCE, "--lower-project", mux], cwd=root, text=True)
    assert "Q3A_PARSE_PROJECT" in parsed and "Q3A_ELABORATED 1" in elaborated
    assert json.loads(lowered)["top_module"] == "mux_clock"

    # Both sources hold their levels. Only changing test_en can trigger q.
    select_edge = claim("check-events", mux, "--property", "c_sample", "--frames", "4",
                        "--cover-input-pattern", "clk_func=00000,clk_test=11111,clk_obs=00100,test_en=01111,d=11111",
                        "--output-dir", root / "select-edge", cwd=root)
    assert select_edge["status"] == "COVERED" and select_edge["global_step"] == 2, select_edge

    fixed_mux = []
    for level in range(2):
        fixed = root / f"mux-mode-{level}.q3a"
        fixed.write_text(mux.read_text(encoding="utf-8") + f"constant test_en {level}\n", encoding="utf-8")
        fixed_mux.append(fixed)
        witness = root / f"mode-{level}"
        result = claim("check-events", fixed, "--property", "c_sample", "--frames", "4",
                       "--output-dir", witness, cwd=root)
        assert result["status"] == "COVERED" and result["fixed_inputs"] == {"test_en": level}, result
        assert claim("verify-events", fixed, "--property", "c_sample", "--evidence-dir", witness,
                     cwd=root)["status"] == "REVALIDATED"
    mismatch = subprocess.run([SOURCE, "verify-events", fixed_mux[1], "--property", "c_sample",
                               "--evidence-dir", root / "mode-0"], cwd=root, capture_output=True, text=True)
    assert mismatch.returncode != 0 and json.loads(mismatch.stdout)["status"] != "REVALIDATED", mismatch

    memory = project_from(root, "large_ram", """
module large_ram #(parameter DW=32) (input logic clk, we, input logic [10:0] ra, wa,
                 input logic [DW-1:0] wd, output logic [DW-1:0] rd, output logic ack);
    logic [DW-1:0] mem [0:2047];
    always_ff @(posedge clk) begin
        ack <= we;
        if (we) mem[wa] <= wd;
        rd <= mem[ra];
    end
    p_control: assert property (@(posedge clk) we |=> ack);
    c_read: cover property (@(posedge clk) rd == DW'(42));
endmodule
""")
    original = memory.read_text(encoding="utf-8") + profile
    memory.write_text(original + "parameter DW 8\n", encoding="utf-8")
    exact = claim("properties", memory, "--json", cwd=root)
    assert exact["status"] == "PROPERTIES" and len(exact["properties"]) == 2, exact

    memory.write_text(original, encoding="utf-8")
    symbolic = claim("properties", memory, "--json", cwd=root)
    assert symbolic["status"] == "PROPERTIES" and len(symbolic["properties"]) == 2, symbolic

    memory.write_text(original + "abstract_memory mem\n", encoding="utf-8")
    proof = root / "control-proof"
    proven = claim("prove-events", memory, "--property", "p_control", "--output-dir", proof, cwd=root)
    assert proven["status"] == "PROVEN" and proven["abstract_memories"] == ["mem"], proven
    assert claim("verify-event-proof", memory, "--property", "p_control", "--evidence-dir", proof,
                 cwd=root)["status"] == "PROOF_REVALIDATED"

    abstract = root / "abstract-cover"
    witness = claim("check-events", memory, "--property", "c_read", "--frames", "3",
                    "--output-dir", abstract, cwd=root, code=1)
    assert witness["status"] == "ABSTRACT_COVER" and witness["may_be_spurious"], witness
    rechecked = claim("verify-events", memory, "--property", "c_read", "--evidence-dir", abstract, cwd=root)
    assert rechecked["status"] == "REVALIDATED" and rechecked["may_be_spurious"], rechecked

    no_clock = project_from(root, "clockless", "module clockless(input logic a, output logic y); assign y = a; endmodule")
    with no_clock.open("a", encoding="utf-8") as manifest:
        manifest.write(profile)
    diagnostic = subprocess.run([SOURCE, "properties", no_clock, "--json"], cwd=root,
                                capture_output=True, text=True)
    assert diagnostic.returncode != 0, diagnostic
    messages = json.loads(diagnostic.stdout)["diagnostics"]
    assert any("module 'clockless' has no clock" in message["message"]
               and message["location"]["line"] == 1 for message in messages), messages


def report_2412_symbolic_memory(cwd):
    root = cwd / "report-2412-symbolic-memory"
    root.mkdir()
    project = project_from(root, "sparse_ram", """
module sparse_ram(input logic clk, we, input logic [16:0] ra, rb, wa,
                  input logic [31:0] wd, output logic [31:0] a, b);
    logic [31:0] mem [0:65535];
    assign a = mem[ra];
    assign b = mem[rb];
    always_ff @(posedge clk) if (we) mem[wa] <= wd;
    p_alias: assert property (@(posedge clk) ra[16] || ra != rb || a == b);
    p_written: assert property (@(posedge clk)
        we && !wa[16] |=> ra != $past(wa) || a == $past(wd));
    c_distinct: cover property (@(posedge clk)
        !ra[16] && !rb[16] && ra != rb && a != b);
endmodule
""")
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-EVENT-MASK-R18\n")
    model = json.loads(claim("--lower-project", project, "--json", cwd=root)["tir"])
    assert len(model["signals"]) < 100 and model["symbolic_memories"][0]["last"] == 65535
    assert not any(signal["name"] == "mem" for signal in model["signals"])

    for property_name in ("p_alias", "p_written"):
        for strategy in ("one-shot", "incremental"):
            output = root / f"{property_name}-{strategy}"
            search = ("--search", "incremental") if strategy == "incremental" else ()
            result = claim("check-events", project, "--property", property_name, "--frames", "4",
                           *search, "--output-dir", output, cwd=root, code=1)
            assert result["bounded_status"] == "BOUNDED_PASS", result

    proof = root / "alias-proof"
    proven = claim("prove-events", project, "--engine", "induction", "--k", "1",
                   "--property", "p_alias", "--output-dir", proof, cwd=root)
    assert proven["status"] == "PROVEN", proven
    verified = claim("verify-event-proof", project, "--property", "p_alias",
                     "--evidence-dir", proof, cwd=root)
    assert verified["status"] == "PROOF_REVALIDATED", verified

    witness = root / "distinct-witness"
    covered = claim("check-events", project, "--property", "c_distinct", "--frames", "3",
                    "--output-dir", witness, cwd=root)
    assert covered["status"] == "COVERED", covered
    replay = claim("verify-events", project, "--property", "c_distinct",
                   "--evidence-dir", witness, cwd=root)
    assert replay["status"] == "REVALIDATED", replay


    signed_ram = project_from(root, "signed_ram", """
module signed_ram(input logic clk, first_write, last_write,
    input logic signed [11:0] idx, output logic [15:0] a, b);
    logic [15:0] mem [-1024:1024];
    assign a = mem[idx];
    assign b = mem[idx];
    always_ff @(posedge clk) begin
        if (first_write) mem[12'shfff] <= 16'h1234;
        if (last_write)  mem[12'shfff] <= 16'h4321;
    end
    p_same: assert property (@(posedge clk) idx != 12'shfff || a == b);
    p_priority: assert property (@(posedge clk) last_write |=>
        idx != 12'shfff || a == 16'h4321);
    c_outside: cover property (@(posedge clk) idx == 12'sd1500 && a != b);
endmodule
""")
    with signed_ram.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-EVENT-MASK-R18\n")
    for property_name in ("p_same", "p_priority"):
        for strategy, search in (("one-shot", ()), ("incremental", ("--search", "incremental"))):
            checked = claim("check-events", signed_ram, "--property", property_name,
                            "--frames", "2", *search, "--output-dir", root / f"{property_name}-{strategy}",
                            cwd=root, code=1)
            assert checked["bounded_status"] == "BOUNDED_PASS", checked
    outside = root / "outside"
    checked = claim("check-events", signed_ram, "--property", "c_outside", "--frames", "2",
                    "--output-dir", outside, cwd=root)
    assert checked["status"] == "COVERED", checked
    checked = claim("verify-events", signed_ram, "--property", "c_outside",
                    "--evidence-dir", outside, cwd=root)
    assert checked["status"] == "REVALIDATED", checked


def event_compound_clock_and_reset(cwd):
    root = cwd / "event-compound-controls"
    root.mkdir()
    profile = "option profile Q3A-EVENT-MASK-R18"

    def check(project, prop, pattern, label):
        output = root / label
        result = claim("check-events", project, "--property", prop, "--frames", "4",
                       "--cover-input-pattern", pattern, "--output-dir", output, cwd=root)
        assert result["status"] == "COVERED" and result["global_step"] == 3, result
        assert claim("verify-events", project, "--property", prop, "--evidence-dir", output,
                     cwd=root)["status"] == "REVALIDATED"

    reset = project_from(root, "mixed_reset", """
module mixed_reset(input logic clk, obs, port_reset_n, src_data, d, bypass,
                   output logic q = 1'b1, mux_q = 1'b1, port_q = 1'b1);
    logic [1:0] src = 2'b01;
    always_ff @(posedge clk) src <= {1'b0, src_data};
    wire reset_n = src[0] | bypass;
    wire mux_reset_n = bypass ? port_reset_n : src[0];
    wire port_mux_reset_n = bypass ? port_reset_n : 1'b1;
    always_ff @(posedge clk or negedge reset_n)
        if (!reset_n) q <= 1'b0; else q <= d;
    always_ff @(posedge clk or negedge mux_reset_n)
        if (!mux_reset_n) mux_q <= 1'b0; else mux_q <= d;
    always_ff @(posedge clk or negedge port_mux_reset_n)
        if (!port_mux_reset_n) port_q <= 1'b0; else port_q <= d;
    c_reset: cover property (@(posedge obs) !obs && !q && !mux_q && port_q);
    c_input: cover property (@(posedge obs) !obs && q && !mux_q && !port_q);
endmodule
""")
    with reset.open("a", encoding="utf-8") as manifest:
        manifest.write(profile + "\n")
    check(reset, "c_reset", "clk=01111,obs=00010,port_reset_n=11111,src_data=00000,d=11111,bypass=00000",
          "register-assertion-after-clock")
    check(reset, "c_reset", "clk=01111,obs=00010,port_reset_n=11111,src_data=00000,d=11111,bypass=11000",
          "port-assertion-with-clock-held")
    check(reset, "c_reset", "clk=01111,obs=00010,port_reset_n=11111,src_data=00000,d=11111,bypass=00111",
          "reset-release-holds-state")
    check(reset, "c_input", "clk=00000,obs=00010,port_reset_n=11000,src_data=00000,d=11111,bypass=11111",
          "input-mux-assertion")

    clock = project_from(root, "inverted_clock_mux", """
module inverted_clock_mux(input logic clk_a, clk_b, obs, select_b, d, output logic q = 1'b0);
    wire inverse_a = ~clk_a;
    wire capture = select_b ? clk_b : inverse_a;
    always_ff @(posedge capture) q <= d;
    c_capture: cover property (@(posedge obs) q);
    c_hold: cover property (@(posedge obs) !q);
endmodule
""")
    with clock.open("a", encoding="utf-8") as manifest:
        manifest.write(profile + "\n")
    check(clock, "c_capture", "clk_a=11000,clk_b=00000,obs=00010,select_b=00000,d=11111",
          "falling-source-captures")
    check(clock, "c_hold", "clk_a=11000,clk_b=00000,obs=00010,select_b=11111,d=11111",
          "unselected-falling-source-holds")
    check(clock, "c_capture", "clk_a=11111,clk_b=11111,obs=00010,select_b=00111,d=11111",
          "select-transition-captures")


def asynchronous_set_reset_priority(cwd):
    from itertools import product

    root = cwd / "async-set-reset-priority"
    root.mkdir()
    source = """
module ff_rs(input logic clk, rst_n, set_n, d, output logic q);
    always_ff @(posedge clk or negedge set_n, negedge rst_n)
        if (!rst_n) q <= 1'b0;
        else if (!set_n) q <= 1'b1;
        else q <= d;
    c_q: cover property (@(posedge clk) q);
endmodule
"""
    project = project_from(root, "ff_rs", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-EVENT-MASK-R18\n")

    model = json.loads(claim("--lower-project", project, "--json", cwd=root)["tir"])
    next_q = next(eq["expression"] for eq in model["next_state_equations"] if eq["target"] == "q")

    def evaluate(node, signals):
        kind, value, operands = node["kind"], node["value"], node["operands"]
        if kind == "signal":
            return signals[value]
        if kind == "literal":
            return bool(int(value.split("'b")[1], 2))
        if kind == "constant":
            return bool(int(value, 0))
        if kind == "assignment_resize":
            return evaluate(operands[0], signals)
        if kind == "unary" and value == "!":
            return not evaluate(operands[0], signals)
        if kind == "conditional":
            return evaluate(operands[1 if evaluate(operands[0], signals) else 2], signals)
        if kind == "binary":
            lhs, rhs = (evaluate(operand, signals) for operand in operands)
            if value == "&&":
                return lhs and rhs
            if value == "||":
                return lhs or rhs
        raise AssertionError(node)

    # Enumerate every current/prior level pair. A release while set stays
    # active must hold q until the next modeled event.
    names = (
        "__q3a_event_clk", "__q3a_reset_previous_rst_n", "__q3a_reset_previous_set_n",
        "rst_n", "set_n", "q", "d",
    )
    for edge, prev_rst, prev_set, rst, set_n, q, d in product((False, True), repeat=len(names)):
        enabled = edge or (prev_rst and not rst) or (prev_set and not set_n)
        expected = (rst and (not set_n or d)) if enabled else q
        inputs = dict(zip(names, (edge, prev_rst, prev_set, rst, set_n, q, d)))
        assert evaluate(next_q, inputs) == expected, inputs

    witness = root / "witness"
    assert claim("check-events", project, "--property", "c_q", "--output-dir", witness,
                 "--frames", "2", cwd=root)["status"] == "COVERED"
    assert claim("verify-events", project, "--property", "c_q", "--evidence-dir", witness,
                 cwd=root)["status"] == "REVALIDATED"
    schedule = (witness / "witness.schedule").read_text(encoding="utf-8").splitlines()
    # Sensitivity-list order differs from guard priority.
    assert [line for line in schedule if line.startswith("reset ")] == [
        'reset "q" "rst_n" negedge', 'reset "q" "set_n" negedge',
    ]

    (root / "ff_rs.sv").write_text(source.replace("else if (!set_n)", "else if (set_n)"), encoding="utf-8")
    rejected = subprocess.run([SOURCE, "--lower-project", project], cwd=root, capture_output=True,
                              encoding="utf-8", timeout=60)
    assert rejected.returncode and "each asynchronous control edge must match its guard" in rejected.stderr


def asynchronous_reset_initial_contract(cwd):
    root = cwd / "async-reset-initial-contract"
    root.mkdir()
    project = project_from(root, "initial_reset_demo", """
module initial_reset_demo(input logic clk, rst_n, rst_high, d, d_hi,
                          output logic q_ff, q_always, q_or, q_hi);
    always_ff @(posedge clk, negedge rst_n) begin
        if (!rst_n) q_ff <= 1'b0;
        else q_ff <= d;
    end
    always @(posedge clk, negedge rst_n) begin
        if (!rst_n) q_always <= 1'b0;
        else q_always <= d;
    end
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) q_or <= 1'b0;
        else q_or <= d;
    end
    always_ff @(posedge clk, posedge rst_high) begin
        if (rst_high) q_hi <= 1'b1;
        else q_hi <= d_hi;
    end
    p_startup_reset_ff: assert property (@(posedge clk) !rst_n |=> !q_ff);
    p_startup_reset_always: assert property (@(posedge clk) !rst_n |=> !q_always);
    p_startup_reset_or: assert property (@(posedge clk) !rst_n |=> !q_or);
    p_startup_reset_high: assert property (@(posedge clk) rst_high |=> q_hi);
    logic equal_q;
    assign equal_q = q_ff == q_always;
    // Frame-zero reset is needed to rule out an arbitrary initial mismatch.
    p_initial_cone_equivalence: assert property (@(posedge clk) disable iff (!rst_n)
        q_ff == q_always);
    p_unmasked_initial_failure: assert property (@(posedge clk) rst_n);
    c_reset_release: cover property (@(posedge clk)
        rst_n && !rst_high && !q_ff && !q_always && !q_or && q_hi);
endmodule
""")
    project.write_text(project.read_text(encoding="utf-8") +
        "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
        "option event_cnf compact-v6\n"
        "initial_reset rst_n active_low\n"
        "initial_reset rst_high active_high\n", encoding="utf-8")

    proof = root / "proof"
    for prop in ("p_startup_reset_ff", "p_startup_reset_always", "p_startup_reset_or",
                 "p_startup_reset_high", "p_initial_cone_equivalence"):
        property_proof = root / prop
        result = claim("dev-prove-events", project, "--property", prop,
                       "--output-dir", property_proof, cwd=root)
        assert result["status"] == "PROVEN", result
        checked = claim("dev-verify-event-proof", project, "--property", prop,
                        "--evidence-dir", property_proof, cwd=root)
        assert checked["status"] == "PROOF_REVALIDATED", checked

    explicit_proof = root / "source-invariant"
    invariant_option = ("--invariant-signal", "equal_q")
    proved = claim("dev-prove-events", project, "--property", "p_initial_cone_equivalence",
                   "--output-dir", explicit_proof, *invariant_option, cwd=root)
    assert proved["status"] == "PROVEN", proved
    assert (explicit_proof / "invariant.txt").read_text().splitlines()[-1] == "equal_q"
    verify_args = ("dev-verify-event-proof", project, "--property", "p_initial_cone_equivalence",
                   "--evidence-dir", explicit_proof)
    checked = claim(*verify_args, *invariant_option, cwd=root)
    assert checked["status"] == "PROOF_REVALIDATED", checked
    for wrong_option in ((), ("--invariant-signal", "q_ff")):
        assert claim(*verify_args, *wrong_option, cwd=root, code=2)["status"] == "REJECTED"
    for target, signal, obligation in (
        ("p_initial_cone_equivalence", "q_ff", "consecution"),
        ("p_unmasked_initial_failure", "equal_q", "safety"),
    ):
        failed_proof = root / f"failed-{obligation}"
        rejected = claim("dev-prove-events", project, "--property", target, "--output-dir", failed_proof,
                         "--invariant-signal", signal, cwd=root, code=1)
        assert rejected["status"] == "INCONCLUSIVE", rejected
        assert rejected["stop_detail"]["obligation"] == obligation, rejected
        assert not (failed_proof / "invariant.txt").exists()

    result = claim("dev-check-events", project, "--property", "p_initial_cone_equivalence",
                   "--output-dir", root / "initial-cone-bounded", "--frames", "12", cwd=root, code=1)
    assert result["status"] == "BOUNDED_COMPLETE", result
    initial_failure = root / "initial-failure"
    failed = claim("dev-prove-events", project, "--property", "p_unmasked_initial_failure",
                   "--output-dir", initial_failure, cwd=root)
    assert failed["status"] == "FAIL" and failed["global_step"] == 0, failed
    checked_failure = claim("dev-verify-events", project, "--property", "p_unmasked_initial_failure",
                            "--evidence-dir", initial_failure, cwd=root)
    assert checked_failure["status"] == "REVALIDATED", checked_failure

    witness = root / "cover"
    covered = claim("dev-check-events", project, "--property", "c_reset_release",
                    "--output-dir", witness, "--frames", "1", cwd=root)
    assert covered["status"] == "COVERED", covered
    replayed = claim("dev-verify-events", project, "--property", "c_reset_release",
                     "--evidence-dir", witness, cwd=root)
    assert replayed["status"] == "REVALIDATED", replayed
    schedule = (witness / "witness.schedule").read_text(encoding="utf-8")
    assert schedule.startswith("Q3AFORMAL_EVENT_SCHEDULE 2\n")
    entries = schedule.splitlines()
    assert 'initial "rst_n" 0x0' in entries
    assert 'initial "__q3a_reset_previous_rst_n" 0x1' in entries
    assert 'initial "rst_high" 0x1' in entries
    assert 'initial "__q3a_reset_previous_rst_high" 0x0' in entries

    bad_polarity = project.read_text(encoding="utf-8").replace(
        "initial_reset rst_n active_low", "initial_reset rst_n active_high")
    (root / "wrong-polarity.q3a").write_text(bad_polarity, encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-check-events", root / "wrong-polarity.q3a",
        "--property", "c_reset_release", "--output-dir", root / "wrong-polarity-cover", "--frames", "1"],
        cwd=root, capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode != 0 and "initial_reset polarity does not match RTL asynchronous reset" in rejected.stderr



def hierarchical_event_edges(cwd):
    root = cwd / "hierarchical-event-edges"
    root.mkdir()
    src = """
module event_leaf(input logic tick, clear_n, d, input logic [1:0] select, output logic q, valid);
    always_comb begin
        valid = 1'b1;
        unique case (select)
            2'd0, 2'd1: ;
            default: valid = 1'b0;
        endcase
    end
    logic reset_alias;
    assign reset_alias = clear_n;
    always_ff @(posedge tick or negedge reset_alias) begin
        if (!reset_alias) q <= 1'b0;
        else begin
            case (select)
                2'd0, 2'd1: q <= d;
                default: ;
            endcase
        end
    end
    p_leaf_reset: assert property (@(posedge tick) !clear_n |=> !q);
endmodule
module event_bridge(input logic parent_clk, rst_n, d, input logic [1:0] select, output logic q, valid);
    event_leaf u_leaf(.tick(parent_clk), .clear_n(rst_n), .d(d), .select(select), .q(q), .valid(valid));
endmodule
module event_hierarchy(input logic clk_a, clk_b, rst_a_n, rst_b_n, a, b,
    input logic [1:0] op, output logic qa, qb, va, vb);
    logic reset_pipe;
    assign reset_pipe = rst_a_n;
    event_bridge u_left(.parent_clk(clk_a), .rst_n(reset_pipe), .d(a), .select(op), .q(qa), .valid(va));
    event_leaf u_right(.tick(clk_b), .clear_n(rst_b_n), .d(b), .select(op), .q(qb), .valid(vb));
    logic [64:0] bits;
    logic [6:0] reduced;
    assign bits = {op[1], 62'd0, op[0], a};
    assign reduced = {|bits, ~|bits, &bits, ~&bits, ^bits, ~^bits, ^~bits};
    p_address_decode: assert property (@(posedge clk_b)
        va == !op[1] && vb == !op[1] &&
        reduced == {(op != 2'b0 || a), (op == 2'b0 && !a), 1'b0, 1'b1,
                    (op[1] ^ op[0] ^ a), !(op[1] ^ op[0] ^ a), !(op[1] ^ op[0] ^ a)});
    c_left_reset: cover property (@(posedge clk_a)
        (rst_a_n && a && va && qa) ##1 (rst_a_n && !qa));
endmodule
"""
    project = project_from(root, "event_hierarchy", src)
    for prop in ("u_left.u_leaf.p_leaf_reset", "u_right.p_leaf_reset", "p_address_decode"):
        proof = root / prop
        assert claim("dev-prove-events", project, "--property", prop, "--output-dir", proof,
                     cwd=root)["status"] == "PROVEN"
        assert claim("dev-verify-event-proof", project, "--property", prop, "--evidence-dir", proof,
                     cwd=root)["status"] == "PROOF_REVALIDATED"
    witness = root / "witness"
    assert claim("dev-check-events", project, "--property", "c_left_reset", "--output-dir", witness,
                 "--frames", "4", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_left_reset", "--evidence-dir", witness,
                 cwd=root)["status"] == "REVALIDATED"
    schedule = (witness / "witness.schedule").read_text(encoding="utf-8").splitlines()
    # A sequential child output keeps private storage and a combinational output alias.
    for state, clock, reset in (("u_left.u_leaf.__state_output.q", "clk_a", "rst_a_n"),
                                ("u_right.__state_output.q", "clk_b", "rst_b_n")):
        assert f'state "{state}" "{clock}"' in schedule
        assert f'reset "{state}" "{reset}" negedge' in schedule
    assert 'check "u_left.u_leaf.p_leaf_reset" "clk_a"' in schedule

    bad = project_from(root, "event_hierarchy_bad", src.replace("module event_hierarchy(",
        "module event_hierarchy_bad(").replace(".clear_n(rst_b_n)", ".clear_n(!rst_b_n)"))
    rejected = subprocess.run([SOURCE, "dev-check-events", bad, "--property", "c_left_reset",
                               "--output-dir", root / "bad", "--frames", "1"], cwd=root,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode != 0 and "asynchronous reset requires a one-bit non-clock" in rejected.stderr

    bad = project_from(root, "generated_reset", src.replace("module event_hierarchy(",
        "module generated_reset(").replace("assign reset_pipe = rst_a_n;", "assign reset_pipe = rst_a_n & rst_b_n;"))
    rejected = subprocess.run([SOURCE, "dev-check-events", bad, "--property", "c_left_reset",
                               "--output-dir", root / "generated-reset", "--frames", "1"], cwd=root,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode != 0 and "asynchronous reset requires a one-bit non-clock" in rejected.stderr



def non_ansi_port_projects(cwd):
    root = cwd / "non-ansi-ports"
    root.mkdir()
    project = project_from(root, "legacy_ports", """
module legacy_child(data, q, clk, upper);
    parameter W = 4;
    reg signed [W-1:0] q;
    input clk;
    output upper;
    wire [W-1:0] clean = data ^ 4'b1010;
    input wire [W-1:0] data;
    output signed [W-1:0] q;
    assign upper = clean[W-1];
    always @(posedge clk) q <= clean;
endmodule

module legacy_ports(clk, data, child_q, upper);
    output upper;
    input clk;
    output signed [3:0] child_q;
    input [3:0] data;
    wire signed [3:0] child_q;
    legacy_child u(data, child_q, clk, upper);
    p_port_order: assert property (@(posedge clk) upper == !data[3]);
    p_clocked: assert property (@(posedge clk) data == 4'h2 |=> child_q == 4'h8);
    p_mutation: assert property (@(posedge clk) upper == data[3]);
endmodule
""")
    proof = root / "proof"
    assert claim("prove", project, "--engine", "pdr", "--property", "p_clocked",
                 "--evidence-dir", proof, cwd=root)["status"] == "PROVEN"
    assert "Q3A_PDR_CERTIFICATE VERIFIED" in run(
        "verify-pdr", project, "--property", "p_clocked", "--evidence-dir", proof, cwd=root)
    assert claim("prove", project, "--engine", "bmc", "--property", "p_port_order",
                 "--frames", "1", cwd=root, code=1)["status"] == "BOUNDED_PASS"
    witness = root / "witness"
    assert claim("prove", project, "--engine", "bmc", "--property", "p_mutation",
                 "--frames", "1", "--bundle-dir", witness, cwd=root)["status"] == "BOUNDED_FAIL"
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", witness, "--require-source-model", cwd=root)

    for name, header, body, diagnostic in (
        ("missing_direction", "x, y", "input x;", "missing direction declaration for non-ANSI port 'y'"),
        ("unknown_direction", "x", "input y;", "non-ANSI port declaration is absent from the header"),
        ("duplicate_direction", "x", "input x; output x;", "duplicate direction declaration"),
        ("duplicate_header", "x, x", "input x;", "duplicate non-ANSI port"),
        ("wrong_range", "x", "output [3:0] x; reg [7:0] x;", "redeclaration has different packed bounds"),
        ("write_to_net", "x", "output x; always @* x = 1'b1;", "procedural assignment to wire 'x'"),
    ):
        invalid = project_from(root, name, f"module {name}({header}); {body} endmodule\n")
        rejected = subprocess.run([SOURCE, "--parse-project", invalid], cwd=root, capture_output=True,
                                  encoding="utf-8", timeout=60)
        assert rejected.returncode != 0 and diagnostic in rejected.stderr, rejected.stderr



def synthesis_nba_delays(cwd):
    root = cwd / "synthesis-nba-delays"
    root.mkdir()
    profile = "Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT"
    src = """
module delay_annotations(input logic clk, rst, d, output logic q);
    parameter Tp = 1;
    always @(posedge clk or posedge rst)
        if (rst) q <= #Tp 1'b0;
        else q <= #(Tp+1) d;
    p_reset: assert property (@(posedge clk) rst |=> !q);
    c_data: cover property (@(posedge clk) !rst && q);
endmodule
"""
    project = project_from(root, "delay_annotations", src)
    strict = subprocess.run([SOURCE, "dev-check-events", project, "--property", "p_reset",
                             "--output-dir", root / "strict", "--frames", "1"], cwd=root,
                            capture_output=True, encoding="utf-8", timeout=60)
    assert strict.returncode == 2 and "assignment delays require the event-mask synthesis profile" in strict.stderr

    with project.open("a", encoding="utf-8") as manifest:
        manifest.write(f"option profile {profile}\n")
    proof = root / "proof"
    outcome = claim("dev-prove-events", project, "--property", "p_reset", "--output-dir", proof, cwd=root)
    assert outcome["status"] == "PROVEN" and outcome["profile"] == profile
    limited = claim("dev-prove-events", project, "--property", "p_reset",
                    "--output-dir", root / "limited-proof", "--max-queries", "1", cwd=root, code=1)
    assert limited["status"] == "RESOURCE_LIMIT"
    assert limited["stop_detail"] == {
        "stage": "pdr_search", "reason": "search_queries", "reached": 1, "limit": 1,
    }
    limited_bmc = claim("dev-check-events", project, "--property", "p_reset",
                        "--output-dir", root / "limited-bmc", "--frames", "2", cwd=root, code=1,
                        env=dict(os.environ, Q3A_MEMORY_RESERVE_MIB=str(1 << 30)))
    assert limited_bmc["status"] == "RESOURCE_LIMIT"
    assert limited_bmc["stop_detail"] == {"stage": "setup", "reason": "memory_budget"}
    assert not (root / "limited-proof").exists()
    checked = claim("dev-verify-event-proof", project, "--property", "p_reset", "--evidence-dir", proof, cwd=root)
    assert checked["status"] == "PROOF_REVALIDATED" and checked["profile"] == profile
    model = checked["certificate_model_sha256"]
    for obligation in ("initiation", "consecution", "safety"):
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / f"{obligation}.cnf", proof / f"{obligation}.q3adrat",
            "--model-sha256", model, "--query-kind", f"pdr-{obligation}", cwd=root, executable=CHECKER)
    witness = root / "witness"
    assert claim("dev-check-events", project, "--property", "c_data", "--output-dir", witness,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_data", "--evidence-dir", witness,
                 cwd=root)["status"] == "REVALIDATED"
    assert f"profile {profile}" in (witness / "witness.schedule").read_text(encoding="utf-8")

    released = subprocess.run([SOURCE, "prove", project, "--engine", "bmc", "--property", "p_reset",
                               "--frames", "1"], cwd=root,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert released.returncode == 2 and "event-mask synthesis profile requires a development event command" in released.stderr

    for tag, delay in (("runtime", "d"), ("negative", "(-1)"), ("unresolved", "MISSING")):
        invalid = root / f"{tag}.q3a"
        (root / f"{tag}.sv").write_text(src.replace("#Tp", "#" + delay, 1), encoding="utf-8")
        invalid.write_text(project.read_text(encoding="utf-8").replace("delay_annotations.sv", f"{tag}.sv"),
                           encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-check-events", invalid, "--property", "p_reset",
                                   "--output-dir", root / tag, "--frames", "1"], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2
        assert "nonblocking assignment delay must be a nonnegative integral constant" in rejected.stderr



def unpacked_event_memory(cwd):
    root = cwd / "unpacked-event-memory"
    root.mkdir()
    project = project_from(root, "memory_event_top", """
module memory_tap(input logic [7:0] d, output logic [7:0] q);
    assign q = d;
endmodule
module memory_bank(input logic wr_clk, rd_clk, rst_n, we, re,
    input logic [2:0] wa, ra, input logic [7:0] d, output logic [7:0] peek, captured);
    logic [7:0] mem [4:15];
    always_ff @(posedge wr_clk or negedge rst_n) begin
        if (!rst_n) begin
            for (int i = 4; i <= 7; i++) mem[i] <= 8'h00;
        end else if (we) mem[wa] <= d;
    end
    always_ff @(posedge rd_clk) if (re) captured <= mem[ra];
    memory_tap u_tap(.d(mem[5]), .q(peek));
    p_read_old: assert property (@(posedge rd_clk)
        re && ra == 3'd5 && peek == 8'h55 |=> captured == 8'h55);
    p_reset: assert property (@(posedge wr_clk) !rst_n |=> peek == 8'h00);
    p_out_of_range_holds: assert property (@(posedge wr_clk)
        rst_n && we && wa == 3'd1 && peek == 8'h00 |=> peek == 8'h00);
    c_invalid_read: cover property (@(posedge rd_clk)
        re && ra == 3'd0 ##1 captured == 8'hc3);
endmodule
module memory_event_top(input logic wclk, rclk, rst_n, we, re,
    input logic [2:0] wa, ra, input logic [7:0] d, output logic [7:0] peek, captured);
    memory_bank u(.wr_clk(wclk), .rd_clk(rclk), .rst_n(rst_n), .we(we), .re(re),
        .wa(wa), .ra(ra), .d(d), .peek(peek), .captured(captured));
endmodule
""")
    for name in ("p_read_old", "p_reset", "p_out_of_range_holds"):
        prop = f"u.{name}"
        proof = root / name
        assert claim("dev-prove-events", project, "--property", prop, "--output-dir", proof,
                     cwd=root)["status"] == "PROVEN"
        assert claim("dev-verify-event-proof", project, "--property", prop, "--evidence-dir", proof,
                     cwd=root)["status"] == "PROOF_REVALIDATED"
    witness = root / "witness"
    assert claim("dev-check-events", project, "--property", "u.c_invalid_read", "--output-dir", witness,
                 "--frames", "3", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "u.c_invalid_read", "--evidence-dir", witness,
                 cwd=root)["status"] == "REVALIDATED"
    schedule = (witness / "witness.schedule").read_text(encoding="utf-8")
    assert 'state "u.mem" "wclk"' in schedule and 'reset "u.mem" "rst_n" negedge' in schedule

    invalid = project_from(root, "invalid_memory_driver", """
module invalid_memory_driver(input logic clk, input logic [7:0] d, output logic q);
    logic [3:0] mem [0:1];
    assign mem = d;
    always_ff @(posedge clk) q <= 1'b1;
    p_check: assert property (@(posedge clk) q);
endmodule
""")
    result = subprocess.run([SOURCE, "dev-check-events", invalid, "--property", "p_check",
                             "--output-dir", root / "invalid", "--frames", "1"], cwd=root,
                            capture_output=True, encoding="utf-8", timeout=60)
    assert result.returncode == 2 and "continuous unpacked memory driver requires a single constant element index" in result.stderr



def explicit_synthesis_sensitivity(cwd):
    root = cwd / "explicit-sensitivity"
    root.mkdir()
    profile = "Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT"
    src = """
module legacy_mux(input logic clk, we, input logic [1:0] op, input logic [3:0] d,
    output logic [3:0] y, peek);
    logic [3:0] mem [0:1];
    always_ff @(posedge clk) if (we) mem[op[0]] <= d;
    assign peek = mem[0];
    always @(op or d[3:2], mem[0] or mem[1]) begin
        casex (op)
            2'b1x: y = {2'b00, d[3:2]};
            2'bx1: y = mem[1];
            default: y = mem[op[0]];
        endcase
    end
    p_priority: assert property (@(posedge clk) op[1] |-> y == {2'b00, d[3:2]});
    p_default: assert property (@(posedge clk) op == 2'b00 |-> y == peek);
    c_overlap: cover property (@(posedge clk) op == 2'b11 && d == 4'b1100 && y == 4'b0011);
endmodule
"""
    project = project_from(root, "legacy_mux", src)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write(f"option profile {profile}\n")
    for prop in ("p_priority", "p_default"):
        proof = root / prop
        assert claim("dev-prove-events", project, "--property", prop, "--output-dir", proof,
                     cwd=root)["status"] == "PROVEN"
        assert claim("dev-verify-event-proof", project, "--property", prop, "--evidence-dir", proof,
                     cwd=root)["status"] == "PROOF_REVALIDATED"
    witness = root / "witness"
    assert claim("dev-check-events", project, "--property", "c_overlap", "--output-dir", witness,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_overlap", "--evidence-dir", witness,
                 cwd=root)["status"] == "REVALIDATED"

    for tag, edit, missing in (
        ("missing_memory", " or mem[1]", "mem"),
        ("missing_data", " or d[3:2]", "d"),
    ):
        bad_src = root / f"{tag}.sv"
        bad_src.write_text(src.replace(edit, "", 1), encoding="utf-8")
        bad = root / f"{tag}.q3a"
        bad.write_text(project.read_text(encoding="utf-8").replace("legacy_mux.sv", bad_src.name),
                       encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-check-events", bad, "--property", "p_priority",
                                   "--output-dir", root / tag, "--frames", "1"], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2
        assert f"explicit sensitivity list does not cover all read bits of '{missing}'" in rejected.stderr



def packed_replications(cwd):
    root = cwd / "packed-replications"
    root.mkdir()
    project = project_from(root, "replication_vectors", """
module replica_leaf(input logic [3:0] d, output logic [3:0] q);
    assign q = d;
endmodule
module replication_vectors(input logic clk, d, e, output logic [5:0] repeats,
                           output logic [3:0] mapped);
    localparam integer N = 3;
    localparam logic [5:0] PATTERN = {N{2'b10}};
    assign repeats = {N{d, e}};
    replica_leaf u(.d({(N-1){1'b1, d}}), .q(mapped));
    p_exact: assert property (@(posedge clk)
        PATTERN == 6'b101010 && repeats == {d,e,d,e,d,e} && mapped == {1'b1,d,1'b1,d});
    p_wrong: assert property (@(posedge clk) d && !e |-> repeats == 6'b010101);
endmodule
""")
    assert claim("prove", project, "--engine", "bmc", "--property", "p_exact",
                 "--frames", "1", cwd=root, code=1)["status"] == "BOUNDED_PASS"
    witness = root / "witness"
    assert claim("prove", project, "--engine", "bmc", "--property", "p_wrong", "--frames", "1",
                 "--bundle-dir", witness, cwd=root)["status"] == "BOUNDED_FAIL"
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", witness, "--require-source-model", cwd=root)
    for tag, expression in (("runtime", "{a{1'b1}}"), ("zero", "{0{1'b1}}"),
                            ("oversized", "{8193{1'b0}}")):
        name = f"bad_replication_{tag}"
        bad = project_from(root, name, f"""
module {name}(input logic clk, a, output logic y);
    assign y = {expression};
    p_safe: assert property (@(posedge clk) y);
endmodule
""")
        result = subprocess.run([SOURCE, "--lower-project", bad], cwd=root, capture_output=True,
                                encoding="utf-8", timeout=60)
        expected = "replication requires a positive count"
        if tag == "runtime":
            expected = "replication count must be a statically resolved integral constant"
        assert result.returncode != 0 and expected in result.stderr, result.stderr



def open_output_connections(cwd):
    root = cwd / "open-output-connections"
    root.mkdir()
    project = project_from(root, "open_outputs", """
module open_leaf(input logic clk, input logic [3:0] data, output logic [3:0] private_data,
                 output logic [3:0] forwarded);
    always_ff @(posedge clk) private_data <= data;
    assign forwarded = ~private_data;
    p_private: assert property (@(posedge clk) data == 4'ha |=> private_data == 4'ha);
endmodule
module open_bridge(input logic clk, input logic [3:0] data, output logic [3:0] y);
    open_leaf u_child(.clk(clk), .data(data), .forwarded(y), .private_data());
endmodule
module open_outputs(input logic clk, input logic [3:0] data, output logic [3:0] a, b);
    open_bridge u_bridge(.clk(clk), .data(data), .y(a));
    open_leaf u_leaf(clk, data, , b);
    p_correct: assert property (@(posedge clk) data == 4'ha |=> a == 4'h5 && b == 4'h5);
    p_injected: assert property (@(posedge clk) data == 4'ha |=> a == 4'ha);
endmodule
""")
    assert claim("prove", project, "--engine", "bmc", "--property", "p_correct",
                 "--frames", "2", cwd=root, code=1)["status"] == "BOUNDED_PASS"
    witness = root / "witness"
    assert claim("prove", project, "--engine", "bmc", "--property", "p_injected",
                 "--frames", "2", "--bundle-dir", witness, cwd=root)["status"] == "BOUNDED_FAIL"
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", witness, "--require-source-model", cwd=root)

    for prop in ("p_correct", "u_bridge.u_child.p_private"):
        proof = root / prop
        assert claim("dev-prove-events", project, "--property", prop, "--output-dir", proof,
                     cwd=root)["status"] == "PROVEN"
        assert claim("dev-verify-event-proof", project, "--property", prop, "--evidence-dir", proof,
                     cwd=root)["status"] == "PROOF_REVALIDATED"

    for named in (True, False):
        name = "bad_open_named" if named else "bad_open_positional"
        bindings = ".d(), .q(y)" if named else ", y"
        bad = project_from(root, name, f"""
module input_required(input logic d, output logic q);
    assign q = d;
endmodule
module {name}(input logic clk, output logic y);
    input_required u({bindings});
    p_check: assert property (@(posedge clk) y);
endmodule
""")
        result = subprocess.run([SOURCE, "--elaborate-project", bad], cwd=root,
                                capture_output=True, encoding="utf-8", timeout=60)
        assert result.returncode != 0 and "input port 'd' cannot be left open" in result.stderr



def implicit_wires_in_synthesis(cwd):
    root = cwd / "implicit-wires"
    root.mkdir()
    src = """
module net_source(input logic a, output logic inter);
    assign inter = ~a;
endmodule
module net_consumer(input logic d, output logic q);
    assign q = d;
endmodule
module legacy_implicit(input logic clk, a, output logic q, stored);
    net_consumer u_consumer(.d(bridge_net), .q(q));
    net_source u_source(.a(a), .inter(bridge_net));
    assign copy_net = q;
    always_ff @(posedge clk) stored <= copy_net;
    p_bridge: assert property (@(posedge clk) q == !a);
    p_stored: assert property (@(posedge clk) !a |=> stored);
endmodule
"""
    project = project_from(root, "legacy_implicit", src)
    strict = subprocess.run([SOURCE, "dev-check-events", project, "--property", "p_bridge",
                             "--output-dir", root / "strict", "--frames", "1"], cwd=root,
                            capture_output=True, encoding="utf-8", timeout=60)
    assert strict.returncode == 2 and "unresolved signal or constant 'bridge_net'" in strict.stderr
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    for prop in ("p_bridge", "p_stored"):
        proof = root / prop
        assert claim("dev-prove-events", project, "--property", prop, "--output-dir", proof,
                     cwd=root)["status"] == "PROVEN"
        assert claim("dev-verify-event-proof", project, "--property", prop, "--evidence-dir", proof,
                     cwd=root)["status"] == "PROOF_REVALIDATED"

    broken = root / "undriven.q3a"
    (root / "undriven.sv").write_text(src.replace(".inter(bridge_net)", ".inter()"), encoding="utf-8")
    broken.write_text(project.read_text(encoding="utf-8").replace("legacy_implicit.sv", "undriven.sv"),
                      encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-check-events", broken, "--property", "p_bridge",
                               "--output-dir", root / "broken", "--frames", "1"], cwd=root,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "implicit wire 'bridge_net' has no driver" in rejected.stderr



def cases_without_default(cwd):
    root = cwd / "cases-without-default"
    root.mkdir()
    project = project_from(root, "case_coverage", """
module case_coverage(input logic clk, input logic [1:0] op, output logic pair, fallback);
    always_comb begin
        case (op)
            {1'b0, 1'b0}, 2'b11: pair = 1'b1;
            2'b01: pair = 1'b0;
            2'b10: pair = 1'b0;
        endcase
    end
    always_comb begin
        fallback = 1'b0;
        case (op)
            2'b11: fallback = 1'b1;
        endcase
    end
    p_safe: assert property (@(posedge clk) pair == (op[1] == op[0]) && fallback == (op == 2'b11));
endmodule
""")
    assert claim("prove", project, "--engine", "bmc", "--property", "p_safe",
                 "--frames", "1", cwd=root, code=1)["status"] == "BOUNDED_PASS"
    bad = project_from(root, "uncovered_case", """
module uncovered_case(input logic clk, input logic [1:0] op, output logic y);
    always_comb case (op)
        2'd0, 2'd1: y = 1'b0;
        2'd2: y = 1'b1;
        2'd2: y = 1'b0;
    endcase
    p_check: assert property (@(posedge clk) y);
endmodule
""")
    match = subprocess.run([SOURCE, "--lower-project", bad], cwd=root,
                           capture_output=True, encoding="utf-8", timeout=60)
    assert match.returncode != 0 and "every control path" in match.stderr


def mixed_packed_slice_drivers(cwd):
    root = cwd / "mixed-packed-slice-drivers"
    root.mkdir()
    src = """
module mixed_leaf(input logic clk, input logic d, output logic q);
    always_ff @(posedge clk) q <= d;
endmodule
module split_leaf(input logic [1:0] d, output wire [1:0] q);
    assign q[0] = d[0];
    assign q[1] = d[1];
endmodule
module mixed_ports(input logic clk, d, input logic [1:0] low,
                   output wire [7:0] bus_data);
    mixed_leaf u7(.clk(clk), .d(d), .q(bus_data[7]));
    mixed_leaf u3(.clk(clk), .d(!d), .q(bus_data[3]));
    split_leaf u_low(.d(low), .q(bus_data[2:1]));
    assign bus_data[6:4] = 3'b010;
    assign bus_data[0] = 1'b1;
    p_seq: assert property (@(posedge clk) d |=> bus_data[7] && !bus_data[3]);
    p_map: assert property (@(posedge clk)
        bus_data[6:4] == 3'b010 && bus_data[2:0] == {low, 1'b1});
endmodule
"""
    project = project_from(root, "mixed_ports", src)
    for prop in ("p_map", "p_seq"):
        assert claim("prove", project, "--engine", "bmc", "--property", prop,
                     "--frames", "3", cwd=root, code=1)["status"] == "BOUNDED_PASS"
        proof = root / prop
        assert claim("dev-prove-events", project, "--property", prop,
                     "--output-dir", proof, cwd=root)["status"] == "PROVEN"
        assert claim("dev-verify-event-proof", project, "--property", prop,
                     "--evidence-dir", proof, cwd=root)["status"] == "PROOF_REVALIDATED"

    for name, broken, diagnostic in (
        ("overlap", src.replace("[6:4] = 3'b010", "[7:5] = 3'b010"), "packed bit offset 7"),
        ("incomplete", src.replace("assign bus_data[0] = 1'b1;", ""), "missing packed bit offset 0"),
        ("whole", src.replace("assign bus_data[0] = 1'b1;", "assign bus_data = 8'b0;"),
         "whole-signal and bit-select assignments both drive"),
    ):
        broken = broken.replace("module mixed_ports(", f"module {name}(")
        project = project_from(root, name, broken)
        rejected = subprocess.run([SOURCE, "--lower-project", project], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode != 0 and diagnostic in rejected.stderr, rejected.stderr


def concatenated_child_outputs(cwd):
    root = cwd / "concatenated-child-outputs"
    root.mkdir()
    src = """
module concat_leaf(input logic [4:0] a, output wire [4:0] q);
    assign q = {a[2:0], a[4:3]};
endmodule
module concat_relay(input logic [4:0] a, output wire [4:0] q);
    concat_leaf u(.a(a), .q(q));
endmodule
module concat_register(input logic clk, input logic [4:0] a, output logic [4:0] q);
    always_ff @(posedge clk) q <= a;
endmodule
module concat_outputs(input logic clk, input logic [4:0] a,
    output wire [3:0] y, direct_lower, seq_low, output wire [0:2] asc,
    output wire high, direct_hi, seq_hi);
    concat_relay u_nested(.a(a), .q({y[3:2], {asc[0:0], asc[1], high}}));
    concat_leaf u_direct(a, {direct_hi, direct_lower});
    concat_register u_seq(.clk(clk), .a(a), .q({seq_hi, seq_low}));
    assign y[1:0] = 2'b01;
    assign asc[2] = 1'b0;
    p_nested: assert property (@(posedge clk)
        y == {a[2:1], 2'b01} && asc == {a[0], a[4], 1'b0} && high == a[3]);
    p_direct: assert property (@(posedge clk)
        {direct_hi, direct_lower} == {a[2:0], a[4:3]});
    p_seq: assert property (@(posedge clk) a == 5'b10101 |=> {seq_hi, seq_low} == 5'b10101);
endmodule
"""
    project = project_from(root, "concat_outputs", src)
    for prop in ("p_nested", "p_direct", "p_seq"):
        assert claim("prove", project, "--engine", "bmc", "--property", prop,
                     "--frames", "3", cwd=root, code=1)["status"] == "BOUNDED_PASS"
        proof = root / prop
        assert claim("dev-prove-events", project, "--property", prop,
                     "--output-dir", proof, cwd=root)["status"] == "PROVEN"
        assert claim("dev-verify-event-proof", project, "--property", prop,
                     "--evidence-dir", proof, cwd=root)["status"] == "PROOF_REVALIDATED"

    for name, broken, diagnostic in (
        ("overlap", src.replace("y[1:0] = 2'b01", "y[2:1] = 2'b01"), "packed bit offset 2"),
        ("repeat_destination", src.replace("asc[1], high", "asc[1], y[2]"), "packed bit offset 2"),
        ("incomplete", src.replace("assign asc[2] = 1'b0;", ""), "missing packed bit offset 0"),
        ("width", src.replace("{y[3:2]", "{y[3]"), "exact widths are required"),
        ("constant", src.replace("asc[1], high", "asc[1], 1'b0"), "requires writable signals"),
        ("read_only", src.replace("asc[1], high", "asc[1], clk"), "requires a writable packed signal"),
    ):
        broken = broken.replace("module concat_outputs(", f"module {name}(")
        project = project_from(root, name, broken)
        result = subprocess.run([SOURCE, "--lower-project", project], cwd=root,
                                capture_output=True, encoding="utf-8", timeout=60)
        assert result.returncode != 0 and diagnostic in result.stderr, result.stderr


def dynamic_packed_bit_reads(cwd):
    root = cwd / "dynamic-packed-bit"
    root.mkdir()
    project = project_from(root, "indexed_bits", """
module bit_lane(input logic d, output logic q);
    assign q = d;
endmodule
module indexed_bits(input logic clk, input logic [5:2] data, input logic [-2:1] asc,
                    input logic [69:0] idx, input logic signed [2:0] si,
                    output logic out, child_out, registered);
    always @(data or idx) out = data[idx];
    bit_lane u(.d(asc[si]), .q(child_out));
    always_ff @(posedge clk) registered <= data[idx];
    p_hi: assert property (@(posedge clk) idx == 70'd5 |-> out == data[5]);
    p_lo: assert property (@(posedge clk) idx == 70'd2 |-> out == data[2]);
    p_mid: assert property (@(posedge clk) idx == 70'd3 |-> out == data[3]);
    p_asc: assert property (@(posedge clk) si == -3'sd2 |-> child_out == asc[-2]);
    p_seq: assert property (@(posedge clk) idx == 70'd4 && data[4] |=> registered);
    c_invalid_zero: cover property (@(posedge clk) idx == {1'b1, 69'd2} && !out && data[2]);
    c_invalid_one: cover property (@(posedge clk) idx == {1'b1, 69'd2} && out && !data[2]);
    c_signed_invalid: cover property (@(posedge clk) si == -3'sd3 && child_out);
endmodule
""")
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    strict_source = (root / "indexed_bits.sv").read_text(encoding="utf-8")
    strict = project_from(root, "strict_index", strict_source.replace("module indexed_bits(",
        "module strict_index(").replace("always @(data or idx)", "always_comb"))
    rejected = subprocess.run([SOURCE, "--lower-project", strict], cwd=root,
                               capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode != 0 and "constant" in rejected.stderr, rejected.stderr
    for prop in ("p_hi", "p_lo", "p_mid", "p_asc", "p_seq"):
        proof = root / prop
        assert claim("dev-prove-events", project, "--property", prop, "--output-dir", proof,
                     cwd=root)["status"] == "PROVEN"
        assert claim("dev-verify-event-proof", project, "--property", prop, "--evidence-dir", proof,
                     cwd=root)["status"] == "PROOF_REVALIDATED"
    for prop in ("c_invalid_zero", "c_invalid_one", "c_signed_invalid"):
        trace = root / prop
        assert claim("dev-check-events", project, "--property", prop, "--output-dir", trace,
                     "--frames", "1", cwd=root)["status"] == "COVERED"
        assert claim("dev-verify-events", project, "--property", prop, "--evidence-dir", trace,
                     cwd=root)["status"] == "REVALIDATED"


def level_derived_clock_events(cwd):
    root = cwd / "level-derived-clocks"
    root.mkdir()
    src = """
module clock_levels(input logic clk_a, clk_b, output wire pin, output logic seen_a, seen_b);
    wire first_alias;
    assign first_alias = clk_a;
    assign pin = first_alias;
    always_ff @(posedge clk_a) seen_a <= clk_a;
    always_ff @(posedge clk_b) seen_b <= clk_b;
    p_preponed: assert property (@(posedge clk_a) !clk_a && !pin);
    p_active: assert property (@(posedge clk_a) 1'b1 |=> seen_a);
    p_history: assert property (@(posedge clk_a) !$past(pin));
    p_second: assert property (@(posedge clk_b) !clk_b |=> seen_b);
    c_pair: cover property (@(posedge clk_a) !pin ##1 !pin);
endmodule
"""
    project = project_from(root, "clock_levels", src)
    rejected = subprocess.run([SOURCE, "dev-check-events", project, "--property", "p_preponed",
                               "--output-dir", root / "strict", "--frames", "1"], cwd=root,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "event-mask clock cannot also be read as data" in rejected.stderr
    profile_line = "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write(profile_line)
    for prop in ("p_preponed", "p_active", "p_history", "p_second"):
        evidence = root / prop
        proven = claim("dev-prove-events", project, "--property", prop, "--output-dir", evidence, cwd=root)
        assert proven["status"] == "PROVEN" and proven["schedule"] == "LEVEL_DERIVED_EVENT_MASK"
        assert claim("dev-verify-event-proof", project, "--property", prop, "--evidence-dir", evidence,
                     cwd=root)["status"] == "PROOF_REVALIDATED"

    assert claim("dev-check-events", project, "--property", "c_pair", "--output-dir", root / "too_short",
                 "--frames", "1", cwd=root, code=1)["status"] in ("BOUNDED_COMPLETE", "BOUNDED_INCOMPLETE")
    witness = root / "pair"
    assert claim("dev-check-events", project, "--property", "c_pair", "--output-dir", witness,
                 "--frames", "2", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_pair", "--evidence-dir", witness,
                 cwd=root)["status"] == "REVALIDATED"
    schedule_path = witness / "witness.schedule"
    schedule = schedule_path.read_text(encoding="utf-8")
    assert 'clock_level "clk_a" "__q3a_clock_previous_clk_a"' in schedule
    steps = [line.split() for line in schedule.splitlines() if line.startswith("step ")]
    assert [step[2] for step in steps] == ["0", "-", "1"]
    schedule_path.write_text(schedule.replace("__q3a_clock_previous_clk_a", "__forged_clk_a"),
                             encoding="utf-8")
    assert claim("dev-verify-events", project, "--property", "c_pair", "--evidence-dir", witness,
                 cwd=root, code=2)["status"] == "REJECTED"

    racing = project_from(root, "racing_clock",
        src.replace("module clock_levels(", "module racing_clock(").replace("seen_a <= clk_a", "seen_a <= pin"))
    with racing.open("a", encoding="utf-8") as manifest:
        manifest.write(profile_line)
    rejected = subprocess.run([SOURCE, "dev-check-events", racing, "--property", "p_preponed",
                               "--output-dir", root / "racing", "--frames", "2"], cwd=root,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "requires a delta-cycle model" in rejected.stderr


def bidirectional_event_pins(cwd):
    root = cwd / "bidirectional-event-pins"
    root.mkdir()
    src = """
module pin_bus(input logic clk, oe, input logic [1:0] d,
    inout wire [1:0] pad, other, output logic [1:0] captured);
    assign pad = oe ? d : 2'hz;
    always_ff @(posedge clk) captured <= pad;
    p_local: assert property (@(posedge clk)
        oe && __q3a_inout_pad_external_mask == 2'b00 |-> pad == d);
    p_external: assert property (@(posedge clk)
        !oe && __q3a_inout_pad_external_mask == 2'b11 |-> pad == __q3a_inout_pad_external_data);
    p_agree: assert property (@(posedge clk)
        oe && __q3a_inout_pad_external_data == d |-> pad == d);
    p_partial: assert property (@(posedge clk)
        oe && __q3a_inout_pad_external_mask == 2'b10 |-> pad[0] == d[0]);
    p_capture: assert property (@(posedge clk)
        !oe && __q3a_inout_pad_external_mask == 2'b11 &&
        __q3a_inout_pad_external_data == 2'b10 |=> captured == 2'b10);
    p_passive: assert property (@(posedge clk)
        __q3a_inout_other_external_mask == 2'b11 |-> other == __q3a_inout_other_external_data);
    c_float_zero: cover property (@(posedge clk)
        !oe && __q3a_inout_pad_external_mask == 2'b00 && pad == 2'b00);
    c_float_one: cover property (@(posedge clk)
        !oe && __q3a_inout_pad_external_mask == 2'b00 && pad == 2'b11);
    c_conflict_zero: cover property (@(posedge clk)
        oe && d == 2'b10 && __q3a_inout_pad_external_mask == 2'b10 &&
        __q3a_inout_pad_external_data == 2'b00 && pad == 2'b00);
    c_conflict_one: cover property (@(posedge clk)
        oe && d == 2'b10 && __q3a_inout_pad_external_mask == 2'b10 &&
        __q3a_inout_pad_external_data == 2'b00 && pad == 2'b10);
endmodule
"""
    project = project_from(root, "pin_bus", src)
    rejected = subprocess.run([SOURCE, "dev-check-events", project, "--property", "p_local",
                               "--output-dir", root / "strict", "--frames", "1"], cwd=root,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "bidirectional ports are outside the supported profile" in rejected.stderr
    profile = "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write(profile)
    for prop in ("p_local", "p_external", "p_agree", "p_partial", "p_capture", "p_passive"):
        proof = root / prop
        assert claim("dev-prove-events", project, "--property", prop, "--output-dir", proof,
                     cwd=root)["status"] == "PROVEN"
        assert claim("dev-verify-event-proof", project, "--property", prop, "--evidence-dir", proof,
                     cwd=root)["status"] == "PROOF_REVALIDATED"
    for prop in ("c_float_zero", "c_float_one", "c_conflict_zero", "c_conflict_one"):
        trace = root / prop
        assert claim("dev-check-events", project, "--property", prop, "--output-dir", trace,
                     "--frames", "1", cwd=root)["status"] == "COVERED"
        assert claim("dev-verify-events", project, "--property", prop, "--evidence-dir", trace,
                     cwd=root)["status"] == "REVALIDATED"

    for name, broken, diagnostic in (
        ("multiple", src.replace("assign pad = oe", "assign pad = d; assign pad = oe"),
         "only one internal continuous driver"),
        ("partial", src.replace("assign pad = oe", "assign pad[0] = oe"),
         "requires a whole-pin continuous driver"),
        ("mixed_z", src.replace("2'hz", "2'b0z"), "whole-pin high-impedance branch"),
        ("short_z", src.replace("2'hz", "1'bz"), "whole-pin high-impedance branch"),
        ("child_pin", "module pad_child(inout wire [1:0] pins); endmodule\n" +
         src.replace("assign pad = oe", "pad_child u(.pins(pad)); assign pad = oe"),
         "supported only at the project top"),
    ):
        project = project_from(root, name, broken.replace("module pin_bus(", f"module {name}("))
        with project.open("a", encoding="utf-8") as manifest:
            manifest.write(profile)
        rejected = subprocess.run([SOURCE, "dev-check-events", project, "--property", "p_local",
                                   "--output-dir", root / (name + "-evidence"), "--frames", "1"], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def multidimensional_packed_vectors(cwd):
    root = cwd / "multidimensional-packed"
    root.mkdir()
    (root / "grid_pkg.sv").write_text("""
package grid_pkg;
    localparam int WIDTH = $clog2(9);
    typedef logic [0:2][WIDTH-1:0] grid_t;
    typedef struct packed {
        logic valid;
        grid_t grid;
    } packet_t;
endpackage
""", encoding="utf-8")
    project = project_from(root, "packed_grid", """
module grid_lane(input logic [3:0] d, output logic [3:0] q);
    assign q = d;
endmodule
module packed_grid(input logic clk, marker, input logic [11:0] flat,
    output grid_pkg::packet_t packet, output logic [3:0] middle, saved);
    grid_pkg::grid_t rows;
    assign rows = flat;
    assign packet.valid = marker;
    assign packet.grid[0] = rows[0];
    assign packet.grid[1] = rows[1];
    assign packet.grid[2] = rows[2];
    grid_lane u(.d(rows[1]), .q(middle));
    always_ff @(posedge clk) saved <= packet.grid[2];
    p_layout: assert property (@(posedge clk) packet == {marker, flat});
    p_index: assert property (@(posedge clk)
        packet.grid[0][3] == flat[11] && packet.grid[2][0] == flat[0] && middle == flat[7:4]);
    p_ranges: assert property (@(posedge clk) rows[1:2] == flat[7:0] && rows[0][2:1] == flat[10:9]);
    p_clog2: assert property (@(posedge clk)
        $clog2(0) == 0 && $clog2(1) == 0 && $clog2(32) == 5 && $clog2(65) == 7 &&
        $clog2({1'b1, 70'b0}) == 70);
endmodule
""")
    project.write_text(project.read_text(encoding="utf-8").replace('source systemverilog "packed_grid.sv"',
        'source systemverilog "grid_pkg.sv"\nsource systemverilog "packed_grid.sv"'), encoding="utf-8")
    for prop in ("p_layout", "p_index", "p_ranges", "p_clog2"):
        assert claim("prove", project, "--engine", "bmc", "--property", prop,
                     "--frames", "1", cwd=root, code=1)["status"] == "BOUNDED_PASS"

    dynamic = project_from(root, "dynamic_grid", """
module dynamic_grid(input logic clk, input logic [2:0] index, input logic [1:0] bit_index,
    input logic [1:3][3:0] grid, output logic [3:0] row, output logic bit_value, saved);
    assign row = grid[index];
    assign bit_value = grid[index][bit_index];
    always_ff @(posedge clk) saved <= bit_value;
    p_row: assert property (@(posedge clk) index == 3'd2 |-> row == grid[2]);
    p_bit: assert property (@(posedge clk) index == 3'd3 && bit_index == 2'd2 |-> bit_value == grid[3][2]);
    c_invalid: cover property (@(posedge clk) index == 3'd4 && grid == 12'd0 && row == 4'b1010);
endmodule
""")
    with dynamic.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    for prop in ("p_row", "p_bit"):
        proof = root / prop
        assert claim("dev-prove-events", dynamic, "--property", prop, "--output-dir", proof,
                     cwd=root)["status"] == "PROVEN"
        assert claim("dev-verify-event-proof", dynamic, "--property", prop, "--evidence-dir", proof,
                     cwd=root)["status"] == "PROOF_REVALIDATED"
    trace = root / "invalid"
    assert claim("dev-check-events", dynamic, "--property", "c_invalid", "--output-dir", trace,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", dynamic, "--property", "c_invalid", "--evidence-dir", trace,
                 cwd=root)["status"] == "REVALIDATED"


def packed_arrays_of_structs(cwd):
    root = cwd / "packed-arrays-of-structs"
    root.mkdir()
    (root / "lane_pkg.sv").write_text("""
package lane_pkg;
    typedef logic signed [3:0] delta_t;
    typedef struct packed {
        logic valid;
        delta_t delta;
    } lane_t;
    typedef struct packed {
        lane_t [0:1] lanes;
        delta_t [2:1] deltas;
    } group_t;
endpackage
""", encoding="utf-8")
    rtl = """
module copy_lane_field(input logic [3:0] d, output logic [3:0] q);
    assign q = d;
endmodule
module packed_structs(input logic clk, input logic [17:0] flat,
    output lane_pkg::lane_t [1:0] mirrored, output logic saved);
    lane_pkg::group_t value;
    assign value = flat;
    assign mirrored[1].valid = value.lanes[0].valid;
    copy_lane_field u(.d(value.lanes[0].delta), .q(mirrored[1].delta));
    assign mirrored[0] = value.lanes[1];
    always_ff @(posedge clk) saved <= mirrored[0].delta[0];
    p_layout: assert property (@(posedge clk) mirrored == flat[17:8]);
    p_sign: assert property (@(posedge clk)
        (value.deltas[2] < 0) == flat[7] && (value.lanes[0].delta < 0) == flat[16]);
    p_nested: assert property (@(posedge clk) value.lanes[1].delta[2:1] == flat[10:9]);
endmodule
"""
    project = project_from(root, "packed_structs", rtl)
    project.write_text(project.read_text(encoding="utf-8").replace('source systemverilog "packed_structs.sv"',
        'source systemverilog "lane_pkg.sv"\nsource systemverilog "packed_structs.sv"'), encoding="utf-8")
    for prop in ("p_layout", "p_sign", "p_nested"):
        assert claim("prove", project, "--engine", "bmc", "--property", prop,
                     "--frames", "1", cwd=root, code=1)["status"] == "BOUNDED_PASS"

    dynamic = project_from(root, "dynamic_structs", """
module dynamic_structs(input logic clk, input logic [17:0] flat, input logic [1:0] idx,
    output logic signed [3:0] delta, output logic saved);
    lane_pkg::group_t value;
    assign value = flat;
    assign delta = value.lanes[idx].delta;
    always_ff @(posedge clk) saved <= delta[3];
    p_dynamic: assert property (@(posedge clk) idx == 2'd0 |-> delta == flat[16:13]);
    p_dynamic_sign: assert property (@(posedge clk) idx == 2'd1 |->
        (value.lanes[idx].delta < 0) == flat[11]);
    c_invalid: cover property (@(posedge clk) idx == 2'd2 && flat == 18'd0 && delta == 4'b0110);
endmodule
""")
    dynamic.write_text(dynamic.read_text(encoding="utf-8").replace('source systemverilog "dynamic_structs.sv"',
        'source systemverilog "lane_pkg.sv"\nsource systemverilog "dynamic_structs.sv"\n'
        'option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT'), encoding="utf-8")
    for prop in ("p_dynamic", "p_dynamic_sign"):
        proof = root / prop
        assert claim("dev-prove-events", dynamic, "--property", prop, "--output-dir", proof,
                     cwd=root)["status"] == "PROVEN"
        assert claim("dev-verify-event-proof", dynamic, "--property", prop, "--evidence-dir", proof,
                     cwd=root)["status"] == "PROOF_REVALIDATED"
    trace = root / "invalid"
    assert claim("dev-check-events", dynamic, "--property", "c_invalid", "--output-dir", trace,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", dynamic, "--property", "c_invalid", "--evidence-dir", trace,
                 cwd=root)["status"] == "REVALIDATED"

    (root / "packed_structs.sv").write_text(rtl.replace("value.lanes[1].delta[2:1]", "value.lanes.delta[2:1]"),
                                           encoding="utf-8")
    rejected = subprocess.run([SOURCE, "--lower-project", project], cwd=root,
                               capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode != 0 and "requires a complete element selection" in rejected.stderr, rejected.stderr


def static_generate_events(cwd):
    root = cwd / "static-generate-events"
    root.mkdir()
    src = """
module generated_invert(input logic d, output logic q);
    assign q = !d;
endmodule
module generated_rtl(input logic clk, input logic [3:0] d,
    output logic [3:0] copied, flipped, output logic sampled);
    typedef struct packed { logic data; logic spare; } lane_t;
    generate
        for (genvar i = 0; i < 2; i++) begin : low
            localparam int POS = i;
            lane_t lane;
            assign lane.data = d[POS];
            assign lane.spare = 1'b0;
            assign copied[i] = lane.data;
        end
        for (genvar j = 3; j >= 2; --j) begin : high
            assign copied[j] = d[j];
        end
        for (genvar k = 0; k < 4; k += 2) begin : even
            generated_invert u(.d(d[k]), .q(flipped[k]));
        end
        for (genvar k = 3; k >= 1; k -= 2) begin : odd
            generated_invert u(.d(d[k]), .q(flipped[k]));
        end
        if (0) begin : inactive
            always_ff @(posedge clk) sampled <= 1'b0;
        end
    endgenerate
    always_ff @(posedge clk) sampled <= copied[0];
    p_values: assert property (@(posedge clk) copied == d && flipped == ~d);
    p_sample: assert property (@(posedge clk) d[0] |=> sampled);
endmodule
"""
    project = project_from(root, "generated_rtl", src)
    assert claim("prove", project, "--engine", "bmc", "--property", "p_values",
                 "--frames", "1", cwd=root, code=1)["status"] == "BOUNDED_PASS"
    for prop in ("p_values", "p_sample"):
        proof = root / prop
        assert claim("dev-prove-events", project, "--property", prop, "--output-dir", proof,
                     cwd=root)["status"] == "PROVEN"
        assert claim("dev-verify-event-proof", project, "--property", prop, "--evidence-dir", proof,
                     cwd=root)["status"] == "PROOF_REVALIDATED"

    for name, edit, expected in (
        ("nonadvancing", ("i++)", "i += 0)"), "generate-for update does not advance the genvar"),
        ("wrong_variable", ("i++)", "j++)"), "generate-for update must assign the declared genvar"),
        ("active_process", ("if (0) begin", "if (1) begin"),
         "generated process conflicts with a whole-signal driver"),
    ):
        broken_src = src.replace(*edit).replace("module generated_rtl(", f"module {name}(")
        broken = project_from(root, name, broken_src)
        rejected = subprocess.run([SOURCE, "dev-check-events", broken, "--property", "p_values",
                                   "--output-dir", root / f"{name}-result", "--frames", "1"], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and expected in rejected.stderr, rejected.stderr


def static_exponentiation(cwd):
    root = cwd / "static-exponentiation"
    root.mkdir()
    rtl = """
module static_power(input logic clk, input logic [30:0] data, output logic [30:0] mirrored);
    localparam logic [7:0] WIDENED = 4'd3 ** 16'd4;
    localparam logic [3:0] WRAPPED = 4'd3 ** 64'd4;
    localparam int LEFT_ASSOC = 2 ** 3 ** 2;
    localparam int PRECEDENCE = 2 * 3 ** 2;
    localparam int SIGNED_ODD = (-3) ** 3;
    localparam int NEG_ODD = (-1) ** (-3);
    localparam int NEG_FRACTION = 2 ** (-1);
    localparam int ZERO_ZERO = 0 ** 0;
    localparam logic [127:0] LARGE_EXPONENT = 128'd3 ** 128'h80000000000000000000000000000000;
    localparam logic [7:0] RHS_WIDTH = (4'd3 ** 16'd4) == 4'd1 ? 8'h5a : 8'h00;
    if (2 ** 0 == 1) begin : enabled
        for (genvar stg = 2 ** 0 - 1; stg < 5; stg += 2 ** 0) begin : stage
            localparam int BASE = 2 ** stg - 1;
            for (genvar seg = 0; seg < 2 ** stg; ++seg) begin : segment
                assign mirrored[BASE+seg] = data[BASE+seg];
            end
        end
    end
    logic sampled;
    always_ff @(posedge clk) sampled <= mirrored[30];
    p_elab: assert property (@(posedge clk)
        mirrored == data && WIDENED == 8'd81 && WRAPPED == 4'd1 && LEFT_ASSOC == 64 &&
        PRECEDENCE == 18 && SIGNED_ODD == -27 && NEG_ODD == -1 &&
        NEG_FRACTION == 0 && ZERO_ZERO == 1 && LARGE_EXPONENT == 128'd1 && RHS_WIDTH == 8'h5a);
    c_last: cover property (@(posedge clk) data == 31'h40000000 && mirrored[30]);
endmodule
"""
    project = project_from(root, "static_power", rtl)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    proof = root / "proof"
    result = claim("dev-prove-events", project, "--property", "p_elab", "--output-dir", proof, cwd=root)
    assert result["status"] == "PROVEN", result
    assert claim("dev-verify-event-proof", project, "--property", "p_elab", "--evidence-dir", proof,
                 cwd=root)["status"] == "PROOF_REVALIDATED"
    cover = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_last", "--output-dir", cover,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_last", "--evidence-dir", cover,
                 cwd=root)["status"] == "REVALIDATED"
    for old, new, diagnostic in (
        ("0 ** 0", "0 ** (-1)", "zero raised to a negative exponent has an unknown value"),
        ("seg < 2 ** stg", "seg < 2 ** data", "constant expression references unresolved name 'data'"),
        ("= data[BASE+seg];", "= 2 ** data[BASE+seg];", "operator '**' is outside"),
    ):
        project.with_suffix(".sv").write_text(rtl.replace(old, new), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_elab",
                                   "--output-dir", root / "rejected"], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def split_comb_drivers(cwd):
    root = cwd / "split-comb-drivers"
    root.mkdir()
    rtl = """
module comb_leaf(input logic en, input logic [3:0] a, b, output logic [5:0] y);
    assign y[5:4] = a[1:0];
    always_comb begin
        if (en) y[3:0] = a;
        else y[3:0] = b;
    end
endmodule
module split_comb(input logic clk, en, input logic [3:0] a, b,
                 output logic [5:0] y, child_y);
    logic sampled;
    always_ff @(posedge clk) sampled <= y[0];
    assign y[5] = a[0];
    always @(b[0]) y[4] = b[0];
    always_comb begin
        if (en) y[3:0] = a;
        else y[3:0] = b;
    end
    comb_leaf u_leaf(.en, .a, .b, .y(child_y));
    p_drivers: assert property (@(posedge clk)
        y == {a[0], b[0], (en ? a : b)} && child_y == {a[1:0], (en ? a : b)});
    c_bits: cover property (@(posedge clk)
        en && a == 4'b1011 && b == 4'b0010 && y == 6'b101011 && child_y == 6'b111011);
endmodule
"""
    project = project_from(root, "split_comb", rtl)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    proof = root / "proof"
    result = claim("dev-prove-events", project, "--property", "p_drivers", "--output-dir", proof, cwd=root)
    assert result["status"] == "PROVEN", result
    assert claim("dev-verify-event-proof", project, "--property", "p_drivers", "--evidence-dir", proof,
                 cwd=root)["status"] == "PROOF_REVALIDATED"
    cover = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_bits", "--output-dir", cover,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_bits", "--evidence-dir", cover,
                 cwd=root)["status"] == "REVALIDATED"
    for old, new, diagnostic in (
        ("assign y[5] = a[0];", "assign y[4] = a[0];", "drive packed bit offset 4"),
        ("else y[3:0] = b;", "else y[2:0] = b[2:0];", "not assigned on every control path"),
        ("assign y[5] = a[0];", "", "missing packed bit offset 5"),
        ("always @(b[0]) y[4]", "always @(a[0]) y[4]", "does not cover all read bits"),
    ):
        project.with_suffix(".sv").write_text(rtl.replace(old, new), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_drivers",
                                   "--output-dir", root / "rejected"], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def enum_array_default_width(cwd):
    # A default member or conditional must keep every enum bit in each element.
    workspace = cwd / "enum-array-default-width"
    workspace.mkdir()
    project = project_from(workspace, "enum_array_default", """
module enum_array_default(input logic clk, input logic pick, output logic [5:0] literal, chosen);
    typedef enum logic [2:0] {IDLE=3'd0, WAIT=3'd2, DONE=3'd5} state_t;
    state_t held[2], selected[2];
    always_comb held = '{default: WAIT};
    always_comb selected = '{default: pick ? DONE : WAIT};
    assign literal = {held[1], held[0]};
    assign chosen = {selected[1], selected[0]};
    p_width: assert property (@(posedge clk)
        literal == 6'b010010 && chosen == (pick ? 6'b101101 : 6'b010010));
endmodule
""")
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    proof = workspace / "proof"
    assert claim("dev-prove-events", project, "--property", "p_width", "--output-dir", proof,
                 cwd=workspace)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_width", "--evidence-dir", proof,
                 cwd=workspace)["status"] == "PROOF_REVALIDATED"


def runtime_exact_case_labels(cwd):
    root = cwd / "runtime-case-labels"
    root.mkdir()
    rtl = """
module runtime_labels(input logic clk, a, b, c, input logic [3:0] d,
                      output logic [3:0] y, q);
    logic [3:0] expected_q;
    always_comb begin
        logic first;
        first = a;
        unique case (1'b1)
            first: y = d;
            b, c: y = ~d;
            default: y = 4'h5;
        endcase
    end
    always_ff @(posedge clk) begin
        case (1'b1)
            a: q <= d;
            b, c: q <= ~d;
            default: q <= 4'h5;
        endcase
    end
    always_ff @(posedge clk) expected_q <= a ? d : (b || c) ? ~d : 4'h5;
    p_priority: assert property (@(posedge clk) y == (a ? d : (b || c) ? ~d : 4'h5));
    p_state: assert property (@(posedge clk) 1'b1 |=> q == expected_q);
    c_overlap: cover property (@(posedge clk) a && b && c && d == 4'h3 && y == 4'h3);
endmodule
"""
    project = project_from(root, "runtime_labels", rtl)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    for prop in ("p_priority", "p_state"):
        proof = root / prop
        assert claim("dev-prove-events", project, "--property", prop, "--output-dir", proof,
                     cwd=root)["status"] == "PROVEN"
        assert claim("dev-verify-event-proof", project, "--property", prop, "--evidence-dir", proof,
                     cwd=root)["status"] == "PROOF_REVALIDATED"
    cover = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_overlap", "--output-dir", cover,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_overlap", "--evidence-dir", cover,
                 cwd=root)["status"] == "REVALIDATED"

    four = project_from(root, "runtime_labels_four", """
module runtime_labels_four(input logic clk, input logic [1:0] a, b, c);
    logic [1:0] y;
    logic sampled;
    always_comb begin
        case (a)
            b: y = 2'b01;
            c: y = 2'b10;
            default: y = 2'b11;
        endcase
    end
    always_ff @(posedge clk) sampled <= y[0];
    p_xz: assert property (@(posedge clk) y === (a === b ? 2'b01 : a === c ? 2'b10 : 2'b11));
    c_xz: cover property (@(posedge clk) a === 2'bxz && b === 2'bxz && c === 2'bxz && y === 2'b01);
endmodule
""")
    with four.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    for prop, expected in (("p_xz", "BOUNDED_PASS"), ("c_xz", "COVERED")):
        args = (four, "--property", prop, "--evidence-dir", root / prop, "--steps", "1")
        assert claim("dev-prove-four-state", *args, cwd=root)["status"] == expected
        replay = claim("dev-verify-four-state", *args, cwd=root)
        if expected == "COVERED":
            assert replay["status"] == "COVERED" and replay["source_replayed"], replay
        else:
            assert replay["status"] == "REVALIDATED", replay


def static_enum_casts(cwd):
    root = cwd / "static-enum-casts"
    root.mkdir()
    rtl = """
package cast_types;
    localparam int WIDTH = 3;
    typedef enum logic signed [WIDTH-1:0] {IDLE=3'sd0, RUN=3'sd2} mode_t;
    typedef enum logic signed [WIDTH-1:0] {FOREIGN=3'sd0} other_t;
    localparam mode_t FOLDED = mode_t'(5'b11110);
endpackage
module enum_cast_leaf(input cast_types::mode_t mode, output logic [7:0] widened);
    assign widened = mode;
endmodule
module enum_casts(input logic clk, input logic [4:0] raw, output logic [7:0] expanded, short_expanded, child);
    import cast_types::*;
    typedef mode_t mode_alias_t;
    mode_t selected, narrow_input;
    localparam mode_t FORCED = cast_types::mode_t'('1);
    logic sampled;
    assign selected = mode_alias_t'(raw);
    assign narrow_input = mode_t'($signed(raw[1:0]));
    assign expanded = selected;
    assign short_expanded = narrow_input;
    enum_cast_leaf u_leaf(.mode(cast_types::mode_t'(raw)), .widened(child));
    always_ff @(posedge clk) sampled <= child[0];
    p_cast: assert property (@(posedge clk)
        expanded == {{5{raw[2]}}, raw[2:0]} && child == expanded &&
        short_expanded == {{6{raw[1]}}, raw[1:0]} && FOLDED == -3'sd2 && FORCED == -3'sd1);
    c_unlisted: cover property (@(posedge clk) raw == 5'd9 && selected == 3'd1 && child == 8'd1);
endmodule
"""
    project = project_from(root, "enum_casts", rtl)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    proof = root / "proof"
    result = claim("dev-prove-events", project, "--property", "p_cast", "--output-dir", proof, cwd=root)
    assert result["status"] == "PROVEN", result
    assert claim("dev-verify-event-proof", project, "--property", "p_cast", "--evidence-dir", proof,
                 cwd=root)["status"] == "PROOF_REVALIDATED"
    cover = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_unlisted", "--output-dir", cover,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_unlisted", "--evidence-dir", cover,
                 cwd=root)["status"] == "REVALIDATED"
    for old, new, diagnostic in (
        ("selected = mode_alias_t'(raw);", "selected = other_t'(raw);", "requires a value of the same enum type"),
        (".mode(cast_types::mode_t'(raw))", ".mode(cast_types::other_t'(raw))",
         "requires an actual of the same enum type"),
        ("selected = mode_alias_t'(raw);", "selected = mode_alias_t'(raw) + 3'd1;",
         "requires a value of the same enum type"),
    ):
        project.with_suffix(".sv").write_text(rtl.replace(old, new), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_cast",
                                   "--output-dir", root / "rejected"], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def zero_replication_operand(cwd):
    root = cwd / "zero-replication"
    root.mkdir()
    rtl = """
module zero_repl_leaf(input logic [3:0] data, output logic [3:0] value);
    assign value = data;
endmodule : zero_repl_leaf
module zero_repl(input logic clk, input logic [3:0] data, output logic [3:0] copied);
    localparam int PAD = 0;
    localparam int unsigned THRESHOLD = 13;
    localparam logic [3:0] MAGIC = {{PAD{1'b1}}, 4'd9, {0{1'b0}}};
    logic [7:0] padded;
    logic sampled;
    assign padded = {~THRESHOLD[3:0], {PAD{1'b1}}, data};
    zero_repl_leaf u_leaf(.data({{PAD{1'b1}}, data}), .value(copied));
    always_ff @(posedge clk) sampled <= copied[0];
    p_layout: assert property (@(posedge clk)
        padded == {4'd2, data} && copied == data && MAGIC == 4'd9);
endmodule : zero_repl
"""
    project = project_from(root, "zero_repl", rtl)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    proof = root / "proof"
    assert claim("dev-prove-events", project, "--property", "p_layout", "--output-dir", proof,
                 cwd=root)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_layout", "--evidence-dir", proof,
                 cwd=root)["status"] == "PROOF_REVALIDATED"
    for old, new, diagnostic in (
        ("{~THRESHOLD[3:0], {PAD{1'b1}}, data}", "{{PAD{1'b1}}, {0{1'b0}}}", "at least one nonempty operand"),
        ("{~THRESHOLD[3:0], {PAD{1'b1}}, data}", "{{PAD{1'b1}} + data, 4'b0010}", "positive count outside"),
        ("endmodule : zero_repl_leaf", "endmodule : wrong", "endmodule label does not match"),
    ):
        project.with_suffix(".sv").write_text(rtl.replace(old, new), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_layout",
                                   "--output-dir", root / "rejected"], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def generated_index_bit_selections(cwd):
    root = cwd / "generated-index-bit-selections"
    root.mkdir()
    project = project_from(root, "genvar_bits", """
module genvar_leaf(input logic [2:0] a, output logic [2:0] b);
    assign b = a;
endmodule
module genvar_bits(input logic clk, output logic [11:0] decoded, forwarded);
    logic sampled;
    for (genvar lane = -2; lane < 2; lane++) begin : g_lane
        localparam logic [1:0] LOW = lane[1:0];
        assign decoded[3*(lane+2)+:3] = {lane[31], LOW};
        genvar_leaf u_leaf(.a(lane[2:0]), .b(forwarded[3*(lane+2)+:3]));
    end
    always_ff @(posedge clk) sampled <= decoded[0];
    p_lanes: assert property (@(posedge clk)
        decoded == {3'd1, 3'd0, 3'd7, 3'd6} && forwarded == decoded);
endmodule
""")
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    proof = root / "proof"
    assert claim("dev-prove-events", project, "--property", "p_lanes", "--output-dir", proof,
                 cwd=root)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_lanes", "--evidence-dir", proof,
                 cwd=root)["status"] == "PROOF_REVALIDATED"


def procedural_loop_constant_branches(cwd):
    root = cwd / "procedural-loop-constant-branches"
    root.mkdir()
    project = project_from(root, "event_table", """
module event_table(input logic clk, select_middle, input logic [4:0] index, output logic [31:0] value);
    logic [31:0] table_bits [32];
    logic sampled;
    always_comb begin
        for (int i = 0; i < 32; i++) begin
            table_bits[i] = '0;
            if (i >= 3) table_bits[i][i-3] = 1'b1;
            if (i == 7 && select_middle) table_bits[i][i-2] = 1'b1;
        end
        for (int unsigned j = 13; j < 32; j++) table_bits[j] = '0;
    end
    assign value = table_bits[index];
    always_ff @(posedge clk) sampled <= value[0];
    p_events: assert property (@(posedge clk)
        value == ((index >= 5'd3 && index <= 5'd12 ? (32'd1 << (index - 5'd3)) : 32'd0) |
                  (index == 5'd7 && select_middle ? 32'd32 : 32'd0)));
    c_events: cover property (@(posedge clk) index == 5'd7 && select_middle && value == 32'd48);
endmodule
""")
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
        manifest.write("option event_cnf compact-v1\n")
    proof = root / "proof"
    assert claim("dev-prove-events", project, "--property", "p_events", "--output-dir", proof,
                 cwd=root)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_events", "--evidence-dir", proof,
                 cwd=root)["status"] == "PROOF_REVALIDATED"
    cover = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_events", "--output-dir", cover,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_events", "--evidence-dir", cover,
                 cwd=root)["status"] == "REVALIDATED"


def runtime_multiplication(cwd):
    root = cwd / "runtime-multiplication"
    root.mkdir()
    rtl = """
module runtime_product(input logic clk, input logic signed [2:0] a,
    input logic signed [3:0] b, input logic [3:0] u);
    logic signed [6:0] signed_product;
    logic [6:0] unsigned_product, reference_unsigned, reference_signed;
    logic [1:0] low_product;
    logic [69:0] wide_product;
    logic sampled;
    assign signed_product = a * b;
    assign unsigned_product = a * u;
    assign low_product = u * b;
    assign wide_product = u * 70'h1_0000_0000_0000_0000;
    assign reference_unsigned = (u[0] ? {4'b0, a} : 7'd0) +
        (u[1] ? {3'b0, a, 1'b0} : 7'd0) +
        (u[2] ? {2'b0, a, 2'b0} : 7'd0) +
        (u[3] ? {1'b0, a, 3'b0} : 7'd0);
    assign reference_signed = (b[0] ? {{4{a[2]}}, a} : 7'd0) +
        (b[1] ? {{3{a[2]}}, a, 1'b0} : 7'd0) +
        (b[2] ? {{2{a[2]}}, a, 2'b0} : 7'd0) -
        (b[3] ? {a[2], a, 3'b0} : 7'd0);
    always_ff @(posedge clk) sampled <= signed_product[0];
    p_products: assert property (@(posedge clk)
        signed_product == reference_signed && unsigned_product == reference_unsigned &&
        low_product == { (u[0] & b[1]) ^ (u[1] & b[0]), u[0] & b[0] } &&
        wide_product == {2'b0, u, 64'b0});
    c_negative: cover property (@(posedge clk)
        a == -3'sd4 && b == 4'sd7 && u == 4'd15 && signed_product == -7'sd28 &&
        unsigned_product == 7'd60 && wide_product[67]);
endmodule
"""
    project = project_from(root, "runtime_product", rtl)
    for option in ("default", "compact-v1"):
        project.write_text("\n".join((
            "Q3AFORMAL_PROJECT 2", "top runtime_product", 'source systemverilog "runtime_product.sv"',
            "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT",
            "option event_cnf compact-v1" if option == "compact-v1" else "",
        )) + "\n", encoding="utf-8")
        proof = root / option
        assert claim("dev-prove-events", project, "--property", "p_products", "--output-dir", proof,
                     cwd=root)["status"] == "PROVEN"
        assert claim("dev-verify-event-proof", project, "--property", "p_products", "--evidence-dir", proof,
                     cwd=root)["status"] == "PROOF_REVALIDATED"
    cover = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_negative", "--output-dir", cover,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_negative", "--evidence-dir", cover,
                 cwd=root)["status"] == "REVALIDATED"


def generate_scoped_types(cwd):
    root = cwd / "generate-scoped-types"
    root.mkdir()
    rtl = """
module gen_types(input logic clk, rst_n, advance, output logic [5:0] flags);
    for (genvar lane = 0; lane < 2; lane++) begin : g_lane
        localparam int WIDTH = lane + 2;
        typedef enum logic [WIDTH-1:0] {STOP=lane+1, RUN} state_t;
        state_t mode_q, mode_d;
        always_comb begin
            mode_d = mode_q;
            if (advance) mode_d = mode_q == STOP ? RUN : STOP;
        end
        always_ff @(posedge clk or negedge rst_n) begin
            if (!rst_n) mode_q <= STOP;
            else mode_q <= mode_d;
        end
        if (1) begin : g_inner
            localparam int WIDTH = 8;
            typedef state_t state_alias_t;
            localparam state_alias_t START = state_alias_t'(lane + 1);
            typedef struct packed {state_alias_t state; logic marker;} flagged_state_t;
            flagged_state_t packed_state;
            assign packed_state = flagged_state_t'({mode_q, 1'b1});
            assign flags[2*lane] = packed_state.state == START && packed_state.marker;
            assign flags[2*lane+1] = ($bits(state_alias_t) == lane + 2) && RUN == lane + 2;
        end
    end
    if (1) begin : g_first
        typedef enum logic [1:0] {STOP=2'd2, RUN} state_t;
        state_t mode;
        assign mode = RUN;
        assign flags[4] = mode == 2'd3;
    end else begin : g_inactive
        typedef enum logic [1:0] {STOP=2'd2, RUN=2'd2} state_t;
    end
    if (1) begin : g_second
        if (1) typedef enum logic {ALT_STOP, ALT_RUN} state_t;
        typedef logic [1:0] state_t;
        state_t mode;
        assign mode = state_t'(5'b10101);
        assign flags[5] = mode == 2'd1;
    end
    p_scope: assert property (@(posedge clk) flags[5:4] == 2'b11 && flags[3] && flags[1]);
    c_flip: cover property (@(posedge clk)
        !rst_n ##1 rst_n && advance && flags[2] && flags[0] ##1 !flags[2] && !flags[0]);
endmodule
"""
    project = project_from(root, "gen_types", rtl)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    proof = root / "proof"
    assert claim("dev-prove-events", project, "--property", "p_scope", "--output-dir", proof,
                 cwd=root)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_scope", "--evidence-dir", proof,
                 cwd=root)["status"] == "PROOF_REVALIDATED"
    cover = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_flip", "--output-dir", cover,
                 "--frames", "5", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_flip", "--evidence-dir", cover,
                 cwd=root)["status"] == "REVALIDATED"
    for old, new, diagnostic in (
        ("else mode_q <= mode_d;", "else mode_q <= 2'd0;", "requires a value of the same enum type"),
        ("assign mode = RUN;", "assign mode = 2'd3;", "requires a value of the same enum type"),
        ("if (1) begin : g_first", "if (0) begin : g_first", "duplicates another encoding"),
    ):
        project.with_suffix(".sv").write_text(rtl.replace(old, new), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_scope",
                                   "--output-dir", root / "rejected"], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def packed_string_literals(cwd):
    root = cwd / "packed-string-literals"
    root.mkdir()
    rtl = r"""
module string_leaf(input logic [15:0] word, output logic [15:0] forwarded);
    assign forwarded = word;
endmodule
module packed_strings #(parameter int WIDTH = 4)(input logic clk, enable,
    output logic [7:0] right_byte, output logic [31:0] padded, output logic feature,
    output logic [15:0] forwarded);
    localparam int USE_DSP = WIDTH < 49 ? "yes" : "no";
    localparam logic [47:0] SPECIAL = "\x41\102\n\t\\\"";
    localparam logic [23:0] WITH_ZERO = "A\000Z";
    localparam logic [15:0] CONTINUED = "a\
b";
    logic sampled;
    assign right_byte = "YZ";
    assign padded = "OK";
    if (USE_DSP == "yes") begin : g_dsp
        assign feature = enable;
    end else begin : g_plain
        assign feature = 1'b0;
    end
    string_leaf u_leaf(.word({"A", ""}), .forwarded(forwarded));
    always_ff @(posedge clk) sampled <= feature;
    p_bytes: assert property (@(posedge clk)
        right_byte == 8'h5a && padded == 32'h00004f4b && feature == enable &&
        SPECIAL == 48'h41420a095c22 && CONTINUED == 16'h6162 &&
        WITH_ZERO == 24'h41005a && forwarded == 16'h4100);
    c_dsp: cover property (@(posedge clk) enable && feature && forwarded == 16'h4100);
endmodule
"""
    project = project_from(root, "packed_strings", rtl)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    source = project.with_suffix(".sv")
    source.write_bytes(rtl.replace("\n", "\r\n").encode("ascii"))
    proof = root / "proof"
    assert claim("dev-prove-events", project, "--property", "p_bytes", "--output-dir", proof,
                 cwd=root)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_bytes", "--evidence-dir", proof,
                 cwd=root)["status"] == "PROOF_REVALIDATED"
    cover = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_dsp", "--output-dir", cover,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_dsp", "--evidence-dir", cover,
                 cwd=root)["status"] == "REVALIDATED"
    for string, diagnostic in ((r'"\x"', "invalid escape"), (r'"\400"', "invalid escape"),
                               ('"' + "a" * 513 + '"', "exceeds 512 bytes")):
        source.write_text(rtl.replace('"OK"', string), encoding="ascii")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_bytes",
                                   "--output-dir", root / "rejected"], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


    four = project_from(root, "packed_string_four", r"""
module packed_string_four(input logic clk, input logic [15:0] word);
    logic sampled;
    logic [15:0] marker;
    assign marker = word === "AB" ? "OK" : "NO";
    always_ff @(posedge clk) sampled <= marker[0];
    p_marker: assert property (@(posedge clk)
        marker === (word === 16'h4142 ? 16'h4f4b : 16'h4e4f));
    c_unknown: cover property (@(posedge clk)
        word === 16'h41x2 && marker === "NO");
endmodule
""")
    with four.open("a", encoding="ascii") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    for prop, expected in (("p_marker", "BOUNDED_PASS"), ("c_unknown", "COVERED")):
        args = (four, "--property", prop, "--evidence-dir", root / prop, "--steps", "1")
        assert claim("dev-prove-four-state", *args, cwd=root)["status"] == expected
        replay = claim("dev-verify-four-state", *args, cwd=root)
        if expected == "COVERED":
            assert replay["status"] == "COVERED" and replay["source_replayed"], replay
        else:
            assert replay["status"] == "REVALIDATED", replay


def unsized_based_literals(cwd):
    root = cwd / "unsized-based-literals"
    root.mkdir()
    rtl = """
module based_leaf(input logic [32:0] word, output logic [32:0] forwarded);
    assign forwarded = word;
endmodule
module based_literals(input logic clk, enable, output logic [7:0] zero,
    output logic [64:0] wide, output logic [63:0] sign_extend, output logic [32:0] forwarded);
    localparam logic [65:0] WIDE_CONST = 'd18_446_744_073_709_551_616;
    localparam logic [31:0] OCTAL_CONST = 'O37;
    logic [63:0] lexical_unsigned;
    logic sampled;
    assign zero = 'b0;
    assign wide = 'H1_0000_0000_0000_0000;
    assign sign_extend = 'SHffff_ffff;
    assign lexical_unsigned = 'hffff_ffff;
    based_leaf u_leaf(.word('h1_0000_0000), .forwarded(forwarded));
    always_ff @(posedge clk) sampled <= enable;
    p_digits: assert property (@(posedge clk)
        zero == 8'd0 && wide == 65'h1_0000_0000_0000_0000 &&
        WIDE_CONST == 66'h1_0000_0000_0000_0000 && OCTAL_CONST == 32'd31 &&
        sign_extend == 64'hffff_ffff_ffff_ffff && lexical_unsigned == 64'h0000_0000_ffff_ffff &&
        forwarded == 33'h1_0000_0000);
    c_digits: cover property (@(posedge clk) enable && wide[64] && sign_extend[63] && zero == 8'd0);
endmodule
"""
    project = project_from(root, "based_literals", rtl)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    proof = root / "proof"
    assert claim("dev-prove-events", project, "--property", "p_digits", "--output-dir", proof,
                 cwd=root)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_digits", "--evidence-dir", proof,
                 cwd=root)["status"] == "PROOF_REVALIDATED"
    cover = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_digits", "--output-dir", cover,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_digits", "--evidence-dir", cover,
                 cwd=root)["status"] == "REVALIDATED"
    for literal, diagnostic in (("'bx", "require known digits"), ("'h1" + "0" * 2048, "out-of-range numeric literal")):
        project.with_suffix(".sv").write_text(rtl.replace("assign zero = 'b0;", f"assign zero = {literal};"),
                                            encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_digits",
                                   "--output-dir", root / "rejected"], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def four_state_indexed_hierarchical_ports(cwd):
    workspace = cwd / "four-state-indexed-hierarchical-ports"
    workspace.mkdir()
    source = """
module cell_port(input logic [1:0] wr_data_i, output logic [1:0] read_o);
    assign read_o = wr_data_i;
endmodule
module bank_ports(input logic [3:0] data, output logic [3:0] inside_read, forwarded);
    for (genvar i = 0; i < 2; i++) begin : lanes
        cell_port u_cell(.wr_data_i({data[2*i], data[2*i+1]}), .read_o(forwarded[2*i+:2]));
        assign inside_read[2*i+:2] = lanes[i].u_cell.wr_data_i;
    end
endmodule
module indexed_ports(input logic clk, selector, input logic [3:0] data,
                     output logic [3:0] seen, inside_read, forwarded);
    bank_ports u_bank(.data(data), .inside_read(inside_read), .forwarded(forwarded));
    for (genvar j = 1; j <= 2; j++) begin : check
        assign seen[2*j-2] = u_bank.lanes[j-1].u_cell.wr_data_i[0];
        assign seen[2*j-1] = u_bank.lanes[j-1].u_cell.read_o[1];
    end
    Layout_A: assert property (@(posedge clk) seen === {data[2], data[3], data[0], data[1]}
        && seen === inside_read && seen === forwarded);
    Data_C: cover property (@(posedge clk) data === 4'b1xz0 && seen === 4'bx10z);
endmodule
"""
    project = project_from(workspace, "indexed_ports", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    proof = workspace / "proof"
    args = (project, "--property", "Layout_A", "--evidence-dir", proof, "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "REVALIDATED"
    assert "Q3A_PROOF_CHECK ACCEPTED" in run(
        "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
        "--model-sha256", checked["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
        cwd=workspace, executable=CHECKER)
    args = (project, "--property", "Data_C", "--evidence-dir", workspace / "cover", "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "COVERED"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "COVERED" and checked["source_replayed"], checked
    for index, diagnostic in (("selector", "constant"), ("9", "unresolved expression name")):
        project.with_suffix(".sv").write_text(source.replace("lanes[j-1]", f"lanes[{index}]"), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-lower-four-state", project], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def four_state_generated_macro_statements(cwd):
    workspace = cwd / "four-state-generated-macro-statements"
    workspace.mkdir()
    source = r"""
`define COVERAGE_LOGIC(COND) \
    if (COND) begin : with_ecc \
        assign status = g_ecc.flag; \
        assign copied = data; \
        always_comb processed = data; \
    end else begin : no_ecc \
        assign status = 1'b0; \
        assign copied = 1'b1; \
        always_comb processed = ~data; \
    end
module lane #(parameter bit ECC = 1'b0)(input logic data, output logic status, copied, processed);
    if (ECC) begin : g_ecc
        logic flag;
        assign flag = data;
    end
    `COVERAGE_LOGIC(ECC)
endmodule
module macro_branches(input logic clk, data, output logic [2:0] enabled, disabled);
    lane #(.ECC(1'b1)) yes(.data(data), .status(enabled[2]), .copied(enabled[1]), .processed(enabled[0]));
    lane #(.ECC(1'b0)) no(.data(data), .status(disabled[2]), .copied(disabled[1]), .processed(disabled[0]));
    Layout_A: assert property (@(posedge clk)
        enabled === {data, data, data} && disabled === {2'b01, ~data});
    Branch_C: cover property (@(posedge clk)
        data === 1'bz && enabled === 3'bzzz && disabled === 3'b01x);
endmodule
"""
    project = project_from(workspace, "macro_branches", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    proof = workspace / "proof"
    args = (project, "--property", "Layout_A", "--evidence-dir", proof, "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
    verified = claim("dev-verify-four-state", *args, cwd=workspace)
    assert verified["status"] == "REVALIDATED"
    assert "Q3A_PROOF_CHECK ACCEPTED" in run(
        "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
        "--model-sha256", verified["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
        cwd=workspace, executable=CHECKER)
    args = (project, "--property", "Branch_C", "--evidence-dir", workspace / "cover", "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "COVERED"
    verified = claim("dev-verify-four-state", *args, cwd=workspace)
    assert verified["status"] == "COVERED" and verified["source_replayed"], verified


def event_hierarchical_packed_reads(cwd):
    workspace = cwd / "event-hierarchical-packed-reads"
    workspace.mkdir()
    source = """
module event_read_lane(input logic clk, rst_n, input logic [1:0] d, output logic [1:0] q);
    logic [1:0] store [2];
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            store[0] <= 2'b00;
            store[1] <= 2'b00;
        end else begin
            store[0] <= ~d;
            store[1] <= d;
        end
    end
    assign q = store[1];
endmodule
module event_read_inner(input logic clk, rst_n, input logic [1:0] d, output logic [1:0] q);
    event_read_lane lane(.clk(clk), .rst_n(rst_n), .d(d), .q(q));
endmodule
module event_cross_read(input logic clk, rst_n, input logic [1:0] d, output logic [1:0] selected);
    logic [1:0] q;
    event_read_inner inner(.clk(clk), .rst_n(rst_n), .d(d), .q(q));
    assign selected = inner.lane.store[1];
    p_alias: assert property (@(posedge clk) selected == q);
    c_value: cover property (@(posedge clk) disable iff (!rst_n)
        inner.lane.store[1] == 2'b10 && selected == 2'b10);
endmodule
"""
    project = project_from(workspace, "event_cross_read", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v6\n"
                       "initial_reset rst_n active_low\n")
    proof = workspace / "proof"
    assert claim("dev-prove-events", project, "--property", "p_alias", "--output-dir", proof,
                 cwd=workspace)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_alias", "--evidence-dir", proof,
                 cwd=workspace)["status"] == "PROOF_REVALIDATED"
    cover = workspace / "cover"
    assert claim("dev-check-events", project, "--property", "c_value", "--output-dir", cover,
                 "--frames", "4", cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_value", "--evidence-dir", cover,
                 cwd=workspace)["status"] == "REVALIDATED"


def four_state_hierarchical_continuous_reads(cwd):
    workspace = cwd / "four-state-hierarchical-continuous-reads"
    workspace.mkdir()
    source = """
module lane(input logic en, input logic [3:0] data);
    typedef struct packed {logic valid; logic [3:0] word;} entry_t;
    entry_t observed;
    assign observed = {en, data};
endmodule
module inner(input logic en, input logic [3:0] data);
    lane u_lane(.en(en), .data(data));
endmodule
module cross_read(input logic clk, en, input logic [3:0] data, output logic [3:0] word,
    output logic active);
    inner u_inner(.en(en), .data(data));
    assign active = u_inner.u_lane.observed.valid;
    if (1) begin : check
        assign word = u_inner.u_lane.observed.word;
    end
    Layout_A: assert property (@(posedge clk) active === en && word === data);
    Layout_C: cover property (@(posedge clk) en === 1'bz && data === 4'b1xz0
        && active === 1'bz && word === 4'b1xz0);
endmodule
"""
    project = project_from(workspace, "cross_read", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    proof = workspace / "proof"
    args = (project, "--property", "Layout_A", "--evidence-dir", proof, "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
    verified = claim("dev-verify-four-state", *args, cwd=workspace)
    assert verified["status"] == "REVALIDATED"
    assert "Q3A_PROOF_CHECK ACCEPTED" in run(
        "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
        "--model-sha256", verified["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
        cwd=workspace, executable=CHECKER)
    args = (project, "--property", "Layout_C", "--evidence-dir", workspace / "cover", "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "COVERED"
    verified = claim("dev-verify-four-state", *args, cwd=workspace)
    assert verified["status"] == "COVERED" and verified["source_replayed"], verified
    for before, after, diagnostic in (
        ("u_lane.observed.valid", "u_lane.absent.valid", "unresolved expression name"),
        (".en(en), .data(data));\n    assign active", ".en(active), .data(data));\n    assign active",
         "combinational dependency cycle"),
    ):
        project.with_suffix(".sv").write_text(source.replace(before, after), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-lower-four-state", project], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def four_state_hierarchical_procedural_reads(cwd):
    workspace = cwd / "four-state-hierarchical-procedural-reads"
    workspace.mkdir()
    source = """
module child_lane(input logic en, tap, input logic [3:0] data);
    logic enabled;
    assign enabled = en;
endmodule
module process_read(input logic clk, en, tap, input logic [3:0] data,
                    output logic active, output logic [3:0] sampled,
                    output logic [1:0] pair);
    child_lane u_lane(.en(en), .tap(tap), .data(data));
    always_ff @(posedge clk)
        if (u_lane.enabled) sampled <= u_lane.data;
        else sampled <= 4'b0;
    always_comb active = u_lane.enabled;
    if (1) begin : reader
        always_comb pair[0] = u_lane.tap;
    end
    assign pair[1] = en;
    Layout_A: assert property (@(posedge clk) active === en && pair === {en, tap});
    Capture_A: assert property (@(posedge clk) en === 1'b1 |=> sampled === $past(data));
    Clear_A: assert property (@(posedge clk) en !== 1'b1 |=> sampled === 4'b0);
    Capture_C: cover property (@(posedge clk)
        (en === 1'b1 && data === 4'b1xz0) ##1 sampled === 4'b1xz0);
endmodule
"""
    project = project_from(workspace, "process_read", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    for name in ("Layout_A", "Capture_A", "Clear_A"):
        args = (project, "--property", name, "--evidence-dir", workspace / name, "--steps", "1")
        assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
        assert claim("dev-verify-four-state", *args, cwd=workspace)["status"] == "REVALIDATED"
    args = (project, "--property", "Capture_C", "--evidence-dir", workspace / "cover", "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-four-state", *args, cwd=workspace)["source_replayed"]
    project.with_suffix(".sv").write_text(
        source.replace("always_comb active = u_lane.enabled;", "always_comb u_lane.enabled = en;"),
        encoding="utf-8",
    )
    rejected = subprocess.run([SOURCE, "dev-lower-four-state", project], cwd=workspace,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "u_lane" in rejected.stderr, rejected.stderr


def four_state_generated_hierarchy_checks(cwd):
    workspace = cwd / "four-state-generated-hierarchy-checks"
    workspace.mkdir()
    source = """
module gen_leaf(input logic clk, rst_n, input logic [3:0] data, output logic [3:0] result);
    localparam logic [2:0] SELECT = 3'bx01;
    wire mixed_signed, signed_z, wide_fill;
    case (3'sbx01)
        7'sbxxxxx01: assign mixed_signed = 1'b0;
        7'b0000x01: assign mixed_signed = 1'b1;
        default: assign mixed_signed = 1'b0;
    endcase
    case (3'sbz01)
        7'sbzzzzz01: assign signed_z = 1'b1;
        default: assign signed_z = 1'b0;
    endcase
    case ('hx3)
        40'hxxxxxxxxx3: assign wide_fill = 1'b1;
        default: assign wide_fill = 1'b0;
    endcase
    case (SELECT)
    default: begin : wrong_default
        absent_type ignored();
    end
    3'bz01: begin : wrong_z
        absent_type ignored();
    end
    3'b001, 3'bx01: begin : check
        always_comb begin
            result[1:0] = data[1:0];
            result[3:2] = data[3:2];
        end
        Match_A: assert property (@(posedge clk) disable iff (!rst_n)
            result === data && mixed_signed && signed_z && wide_fill);
        Delay_A: assert property (@(posedge clk) ##1 result === data && $past(result) === $past(data));
        Lane_C: cover property (@(posedge clk) disable iff (!rst_n)
            result === 4'b1xz0);
        Bad_A: assert property (@(posedge clk) disable iff (!rst_n) result !== 4'b1xz0);
    end
    3'bx01: begin : wrong_duplicate
        absent_type ignored();
    end
    endcase
endmodule
module generated_parent(input logic clk, rst_n, input logic [7:0] data, output logic [7:0] result);
    for (genvar i = 0; i < 2; i++) begin : lanes
        gen_leaf u_leaf(.clk(clk), .rst_n(rst_n), .data(data[i*4 +: 4]), .result(result[i*4 +: 4]));
    end
    if (0) begin : inactive
        absent_type ignored();
    end
endmodule
module wrap_gen(input logic clk, reset_n, input logic [7:0] stimulus, output logic [7:0] observed);
    generated_parent u_parent(.clk(clk), .rst_n(reset_n), .data(stimulus), .result(observed));
endmodule
"""
    project = project_from(workspace, "wrap_gen", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    for lane, check in ((0, "Match_A"), (1, "Delay_A")):
        name = f"u_parent.lanes[{lane}].u_leaf.check.{check}"
        proof = workspace / check
        args = (project, "--property", name, "--evidence-dir", proof, "--steps", "1")
        assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
        verified = claim("dev-verify-four-state", *args, cwd=workspace)
        assert verified["status"] == "REVALIDATED"
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
            "--model-sha256", verified["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
            cwd=workspace, executable=CHECKER)
    for lane, check, status in ((0, "Lane_C", "COVERED"), (1, "Bad_A", "COUNTEREXAMPLE")):
        name = f"u_parent.lanes[{lane}].u_leaf.check.{check}"
        args = (project, "--property", name, "--evidence-dir", workspace / check, "--steps", "1")
        save = ("--save-witness",) if status == "COUNTEREXAMPLE" else ()
        assert claim("dev-prove-four-state", *args, *save, cwd=workspace)["status"] == status
        verified = claim("dev-verify-four-state", *args, cwd=workspace)
        assert verified["status"] == status and verified["source_replayed"], verified
        frame = verified["signals"]
        bits = frame["observed"]
        assert bits == frame["stimulus"] and (bits[4:] if lane == 0 else bits[:4]) == "1xz0", frame
    project.with_suffix(".sv").write_text(source.replace("if (0) begin : inactive", "if (1) begin : inactive"),
                                        encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-lower-four-state", project], cwd=workspace,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "absent_type" in rejected.stderr, rejected.stderr
    project.with_suffix(".sv").write_text(source.replace(
        "result[3:2] = data[3:2];", "if (rst_n) result[3:2] = data[3:2];"), encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-lower-four-state", project], cwd=workspace,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "not assigned on every control path" in rejected.stderr, rejected.stderr


def four_state_dpi_stubs(cwd):
    workspace = cwd / "four-state-dpi-stubs"
    workspace.mkdir()
    source = """
module dpi_probe(input logic clk, data, output logic result);
    if (1) begin : diagnostics
        export "DPI-C" function read_key;
        function automatic int read_key(output bit [127:0] key);
            return 0;
        endfunction : read_key
        assign result = data;
    end
    Data_A: assert property (@(posedge clk) result === data);
endmodule
"""
    project = project_from(workspace, "dpi_probe", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    proof = workspace / "proof"
    args = (project, "--property", "Data_A", "--evidence-dir", proof, "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "REVALIDATED"
    assert "Q3A_PROOF_CHECK ACCEPTED" in run(
        "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
        "--model-sha256", checked["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
        cwd=workspace, executable=CHECKER)
    for before, after, diagnostic in (
        ("return 0;", "key = 1;", "stub body must only return zero"),
        ("function read_key;", "function missing;", "pure functions require input-only arguments"),
        ("export \"DPI-C\" function read_key;",
         "export \"DPI-C\" function read_key; export \"DPI-C\" function missing;",
         "needs a supported stub"),
        ("assign result = data;", "assign result = read_key(data);", "cannot be referenced by RTL"),
    ):
        project.with_suffix(".sv").write_text(source.replace(before, after), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-four-state", project, "--property", "Data_A",
                                   "--evidence-dir", workspace / "reject", "--steps", "1"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def four_state_unsized_based_literals(cwd):
    workspace = cwd / "four-state-unsized-based-literals"
    workspace.mkdir()
    source = """
module literals(input logic clk, input logic [7:0] data, output logic [7:0] narrow,
    output logic [63:0] sign_extended, zero_extended, output logic [64:0] wide,
    output logic [7:0] selected,
    output logic [63:0] leading_x, leading_zero, decimal_x, decimal_z, conditional_z,
    output logic [95:0] lexical_wide);
    localparam int unsigned OFFSET = 'b1;
    assign narrow = 'b1_0000_0001;
    assign sign_extended = 'sB1111_1111_1111_1111_1111_1111_1111_1111;
    assign zero_extended = 'B1111_1111_1111_1111_1111_1111_1111_1111;
    assign wide = 'h1_0000_0000_0000_0000;
    assign selected = (data === 8'b1010_xz01) ? data : 'b0;
    localparam logic [63:0] WIDE_X = 'hx3;
    localparam logic [63:0] MASKED_X = WIDE_X & 64'hf;
    localparam logic [7:0] UNRESOLVED_X = 'h0x3;
    localparam bit [7:0] BINARY_X = UNRESOLVED_X;
    typedef struct packed { logic [3:0] payload; logic flag; } pattern_leaf_t;
    typedef struct packed { pattern_leaf_t leaf; logic [1:0] tag; } pattern_packet_t;
    localparam pattern_packet_t PACKET = '{leaf:'{default:'z}, tag:2'bx1};
    localparam logic [3:0] TABLE [0:1] = '{1:4'b1x0z, default:'z};
    localparam logic [3:0] COPIED_TABLE [0:1] = TABLE;
    assign leading_x = WIDE_X;
    assign leading_zero = 'H0x3;
    assign decimal_x = 'dX_;
    assign decimal_z = 8'd?;
    assign conditional_z = (data[0] === 1'b1) ? 'o?1 : 'b0;
    assign lexical_wide = 'h0z12345678;
    Width_A: assert property (@(posedge clk)
        ('b1 << 31) != 'b0 && ('b1 << 32) == 'b0 &&
        ('h1_0000_0000_0000_0000 << 1) == 'b0 &&
        narrow === 8'h01 && sign_extended === 64'hffff_ffff_ffff_ffff &&
        zero_extended === 64'h0000_0000_ffff_ffff && wide === 65'h1_0000_0000_0000_0000 &&
        OFFSET == 1 && selected === (data === 8'b1010_xz01 ? data : 8'b0) &&
        leading_x === {{60{1'bx}}, 4'h3} && leading_x === 'hX3 &&
        MASKED_X === 64'h3 && UNRESOLVED_X[7:4] === 4'hx && BINARY_X === 8'h03 &&
        PACKET === 7'bzzzzzx1 &&
        COPIED_TABLE[data[0]] === ($isunknown(data[0]) ? 4'bx : (data[0] ? 4'b1x0z : 4'bz)) &&
        leading_zero === {56'h0, 4'hx, 4'h3} &&
        decimal_x === {64{1'bx}} && decimal_z === {56'h0, {8{1'bz}}} &&
        conditional_z === (data[0] === 1'b1 ? {{61{1'bz}}, 3'b001} : 64'b0) &&
        lexical_wide === {60'h0, 4'hz, 32'h12345678});
    Data_C: cover property (@(posedge clk)
        data === 8'b1010_xz01 && selected === 8'b1010_xz01 && conditional_z === 'oZ1);
endmodule
"""
    project = project_from(workspace, "literals", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    proof = workspace / "proof"
    args = (project, "--property", "Width_A", "--evidence-dir", proof, "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "REVALIDATED"
    assert "Q3A_PROOF_CHECK ACCEPTED" in run(
        "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
        "--model-sha256", checked["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
        cwd=workspace, executable=CHECKER)
    args = (project, "--property", "Data_C", "--evidence-dir", workspace / "cover", "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "COVERED"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "COVERED" and checked["source_replayed"], checked
    for literal, diagnostic in (("'dX0", "decimal X/Z literal requires one X or Z digit"),
                                ("'b2", "invalid for the literal base"),
                                ("'h1" + "0" * 2048, "out-of-range numeric literal"),
                                ("'hz" + "0" * 2048, "literal width is outside")):
        project.with_suffix(".sv").write_text(source.replace(
            "assign narrow = 'b1_0000_0001;", f"assign narrow = {literal};"), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-four-state", project, "--property", "Width_A",
                                   "--evidence-dir", workspace / "reject", "--steps", "1"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def static_packed_casts(cwd):
    root = cwd / "static-packed-casts"
    root.mkdir()
    rtl = """
package packed_cast_types;
    typedef enum logic [1:0] {IDLE=2'd0, RUN=2'd2} mode_t;
    typedef struct packed {mode_t mode; logic [1:0] payload;} word_t;
    typedef logic signed [3:0] signed_nibble_t;
    localparam word_t RESET = word_t'(1'b0);
    localparam word_t PRESET = word_t'(6'b111110);
endpackage
module packed_cast_leaf(input packed_cast_types::word_t data, output logic [3:0] copied);
    assign copied = data;
endmodule
module packed_casts #(parameter int W = 4)(input logic clk, input logic signed [2:0] negative,
    input logic [5:0] raw, output packed_cast_types::word_t data, output logic [3:0] copied,
    output logic [7:0] expanded, unsigned_result, local_result);
    import packed_cast_types::*;
    typedef word_t alias_t;
    typedef logic signed [W-1:0] local_word_t;
    mode_t decoded;
    logic sampled;
    always_comb begin
        data = alias_t'(raw);
        decoded = data.mode;
    end
    assign expanded = signed_nibble_t'(negative);
    assign unsigned_result = packed_cast_types::word_t'(negative);
    assign local_result = local_word_t'('1);
    packed_cast_leaf u_leaf(.data(packed_cast_types::word_t'(raw)), .copied(copied));
    always_ff @(posedge clk) sampled <= copied[0];
    p_cast: assert property (@(posedge clk)
        data.mode == raw[3:2] && data.payload == raw[1:0] && copied == raw[3:0] &&
        decoded == raw[3:2] && RESET.mode == IDLE && RESET.payload == 2'd0 &&
        PRESET.mode == 2'd3 && PRESET.payload == 2'd2 &&
        expanded == {{5{negative[2]}}, negative} &&
        unsigned_result == {4'b0000, negative[2], negative} && local_result == 8'hff);
    c_encoding: cover property (@(posedge clk)
        raw == 6'b101101 && decoded == 2'd3 && data.payload == 2'd1);
endmodule
"""
    project = project_from(root, "packed_casts", rtl)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    proof = root / "proof"
    assert claim("dev-prove-events", project, "--property", "p_cast", "--output-dir", proof,
                 cwd=root)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_cast", "--evidence-dir", proof,
                 cwd=root)["status"] == "PROOF_REVALIDATED"
    cover = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_encoding", "--output-dir", cover,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_encoding", "--evidence-dir", cover,
                 cwd=root)["status"] == "REVALIDATED"
    project.with_suffix(".sv").write_text(rtl.replace("decoded = data.mode;", "decoded = alias_t'(raw);"),
                                        encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_cast",
                               "--output-dir", root / "rejected"], cwd=root,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "requires a value of the same enum type" in rejected.stderr, rejected.stderr


def integral_inside_membership(cwd):
    root = cwd / "inside-membership"
    root.mkdir()
    rtl = """
module inside_leaf(input logic present, output logic copied);
    assign copied = present;
endmodule
module membership(input logic clk, input logic [2:0] value, dynamic_item,
    input logic signed [2:0] signed_value, output logic selected, mixed, copied, widened);
    localparam bit FOUND = 4'd9 inside {4'd2, [4'd7:4'd10]};
    localparam bit EMPTY_RANGE = 4'd9 inside {[4'd10:4'd7]};
    logic sampled;
    assign selected = value inside {[3'd1:3'd3], dynamic_item, 3'd3, [3'd7:$]};
    assign mixed = signed_value inside {4'shf, 6'd9};
    assign widened = value + 3'd1 inside {7'd8};
    inside_leaf u_leaf(.present(value inside {[$:3'd2]}), .copied(copied));
    always_ff @(posedge clk) sampled <= selected;
    p_members: assert property (@(posedge clk)
        FOUND && !EMPTY_RANGE && !mixed && (widened == (value == 3'd7)) &&
        (selected == ((value >= 3'd1 && value <= 3'd3) || value == dynamic_item || value == 3'd7)) &&
        (copied == (value <= 3'd2)) &&
        ((signed_value inside {[4'shf:4'sd1]}) == (signed_value >= -3'sd1 && signed_value <= 3'sd1)));
    c_members: cover property (@(posedge clk)
        value == 3'd5 && dynamic_item == 3'd5 && selected && !copied);
endmodule
"""
    project = project_from(root, "membership", rtl)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    proof = root / "proof"
    assert claim("dev-prove-events", project, "--property", "p_members", "--output-dir", proof,
                 cwd=root)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_members", "--evidence-dir", proof,
                 cwd=root)["status"] == "PROOF_REVALIDATED"
    assert claim("dev-check-events", project, "--property", "c_members", "--output-dir", root / "cover",
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_members", "--evidence-dir", root / "cover",
                 cwd=root)["status"] == "REVALIDATED"
    project.with_suffix(".sv").write_text(rtl.replace("[3'd7:$]", "[$:$]"), encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_members",
                               "--output-dir", root / "rejected"], cwd=root,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "requires at least one finite endpoint" in rejected.stderr, rejected.stderr

    four = project_from(root, "membership_four", """
module membership_four(input logic clk, input logic [2:0] word, pattern);
    logic matched, wildcard, range_hit, sampled;
    assign matched = word inside {pattern, 3'b11?};
    assign wildcard = word inside {3'b1?x};
    assign range_hit = word inside {[3'd2:3'd4]};
    always_ff @(posedge clk) sampled <= matched;
    p_xz: assert property (@(posedge clk)
        (matched === ((word ==? pattern) || (word ==? 3'b11?))) &&
        (wildcard === (word[2] == 1'b1)) &&
        (range_hit === ((word >= 3'd2) && (word <= 3'd4))));
    c_xz: cover property (@(posedge clk) word === 3'b1zx && pattern === 3'b110 &&
        matched === 1'bx && wildcard === 1'b1 && range_hit === 1'bx);
    c_true_over_unknown: cover property (@(posedge clk)
        word === 3'b11x && pattern === 3'b110 && matched === 1'b1);
endmodule
""")
    with four.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    for prop, expected in (("p_xz", "BOUNDED_PASS"), ("c_xz", "COVERED"), ("c_true_over_unknown", "COVERED")):
        args = (four, "--property", prop, "--evidence-dir", root / prop, "--steps", "1")
        assert claim("dev-prove-four-state", *args, cwd=root)["status"] == expected
        replay = claim("dev-verify-four-state", *args, cwd=root)
        if expected == "COVERED":
            assert replay["status"] == "COVERED" and replay["source_replayed"], replay
        else:
            assert replay["status"] == "REVALIDATED", replay


def static_size_casts(cwd):
    root = cwd / "static-size-casts"
    root.mkdir()
    rtl = """
package cast_sizes;
    localparam int WIDTH = 5;
    localparam logic signed [7:0] SIGNED_CONST = WIDTH'(-3'sd2);
    localparam logic [7:0] FILL_CONST = (WIDTH - 2)'('1);
endpackage
module width_cast_leaf(input logic [4:0] data, output logic [4:0] copied);
    assign copied = data;
endmodule
module size_casts(input logic clk, input logic signed [2:0] raw, input logic [2:0] data,
    output logic [7:0] widened, truncated, carry, output logic [4:0] child);
    import cast_sizes::*;
    logic sampled;
    assign widened = cast_sizes::WIDTH'(raw);
    assign truncated = (WIDTH - 3)' (raw);
    assign carry = 5'(data + 3'd1);
    width_cast_leaf u_leaf(.data(WIDTH'(data)), .copied(child));
    always_ff @(posedge clk) sampled <= child[0];
    p_cast: assert property (@(posedge clk)
        widened == {{5{raw[2]}}, raw} && truncated == {{6{raw[1]}}, raw[1:0]} &&
        carry == ({5'b0, data} + 8'd1) && child == {2'b00, data} &&
        SIGNED_CONST == -8'sd2 && FILL_CONST == 8'd7);
    c_carry: cover property (@(posedge clk) data == 3'd7 && carry == 8'd8);
endmodule
"""
    project = project_from(root, "size_casts", rtl)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    proof = root / "proof"
    assert claim("dev-prove-events", project, "--property", "p_cast", "--output-dir", proof,
                 cwd=root)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_cast", "--evidence-dir", proof,
                 cwd=root)["status"] == "PROOF_REVALIDATED"
    cover = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_carry", "--output-dir", cover,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_carry", "--evidence-dir", cover,
                 cwd=root)["status"] == "REVALIDATED"
    for width, diagnostic in (("0", "size cast width must be in"), ("8193", "size cast width must be in"),
                              ("(-1)", "size cast width must be nonnegative"),
                              ("raw", "constant expressions")):
        project.with_suffix(".sv").write_text(rtl.replace("5'(data +", f"{width}'(data +"), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_cast",
                                   "--output-dir", root / "rejected"], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def runtime_struct_patterns(cwd):
    root = cwd / "runtime-struct-patterns"
    root.mkdir()
    rtl = """
package pattern_types;
    typedef enum logic [1:0] {IDLE = 2'b00, ACTIVE = 2'b10} mode_t;
    typedef struct packed {logic signed [4:0] amount; mode_t mode;} info_t;
    typedef struct packed {logic ext; logic internal; info_t info;} cause_t;
    localparam cause_t EXTERNAL = '{1'b1, 1'b0, '{5'sd0, IDLE}};
endpackage
module runtime_struct_pattern(input logic clk, outer, inner, input logic signed [2:0] raw,
    output pattern_types::cause_t cause, direct);
    import pattern_types::*;
    cause_t local_cause;
    logic sampled;
    always_comb begin
        local_cause = (outer) ? EXTERNAL :
            (inner ? '{info: '{mode: ACTIVE, amount: raw}, internal: 1'b1, default: 1'b0} :
                     '{1'b0, 1'b0, '{default: '0, mode: IDLE}});
        cause = local_cause;
    end
    assign direct = '{ext: outer, info: '{raw, mode_t'(raw[1:0])}, internal: inner};
    always_ff @(posedge clk) sampled <= cause.ext;
    p_pattern: assert property (@(posedge clk)
        cause.ext == outer && cause.internal == (!outer && inner) &&
        cause.info.amount == ((!outer && inner) ? {{2{raw[2]}}, raw} : 5'b0) &&
        cause.info.mode == ((!outer && inner) ? ACTIVE : IDLE) &&
        direct.ext == outer && direct.internal == inner &&
        direct.info.amount == {{2{raw[2]}}, raw} && direct.info.mode == raw[1:0]);
    c_negative: cover property (@(posedge clk)
        !outer && inner && raw == -3'sd2 && cause.info.amount == -5'sd2 && cause.info.mode == ACTIVE);
endmodule
"""
    project = project_from(root, "runtime_struct_pattern", rtl)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    proof = root / "proof"
    assert claim("dev-prove-events", project, "--property", "p_pattern", "--output-dir", proof,
                 cwd=root)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_pattern", "--evidence-dir", proof,
                 cwd=root)["status"] == "PROOF_REVALIDATED"
    cover = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_negative", "--output-dir", cover,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_negative", "--evidence-dir", cover,
                 cwd=root)["status"] == "REVALIDATED"
    for old, new, diagnostic in (
        ("mode: ACTIVE", "mode: 2'b10", "requires a value of the same enum type"),
        ("mode: ACTIVE", "unknown: ACTIVE", "unknown assignment pattern field"),
        ("mode: ACTIVE, amount: raw", "mode: ACTIVE, mode: IDLE", "duplicate assignment pattern field"),
        ("mode: ACTIVE, amount: raw", "mode: ACTIVE", "assignment pattern omits field"),
        ("mode: ACTIVE, amount: raw", "ACTIVE, amount: raw", "mixes named and positional entries"),
    ):
        project.with_suffix(".sv").write_text(rtl.replace(old, new), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_pattern",
                                   "--output-dir", root / "rejected"], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def generated_procedural_drivers(cwd):
    root = cwd / "generated-procedural"
    root.mkdir()
    rtl = """
module generated_proc(input logic clk_a, clk_b, rst_n, en, i, input logic [3:0] d,
    output logic [3:0] q, comb, output logic [1:0] scoped_observed);
    logic [1:0] ref_a, ref_b;
    generate
        for (genvar i = 0; i < 4; i++) begin : lane
            if (i < 2) begin : left
                always_ff @(posedge clk_a or negedge rst_n)
                    if (!rst_n) q[i] <= 1'b0;
                    else if (en) q[i] <= d[i];
            end else begin : right
                always_ff @(posedge clk_b or negedge rst_n)
                    if (!rst_n) q[i] <= 1'b0;
                    else if (en) q[i] <= d[i];
            end
            always_comb comb[i] = d[i] ^ q[i];
        end
        if (1) begin : scoped
            logic [1:0] local_register;
            always_ff @(posedge clk_a or negedge rst_n)
                if (!rst_n) local_register <= 2'b00;
                else if (en) local_register <= d[1:0];
            assign scoped_observed = local_register;
        end
    endgenerate
    always_ff @(posedge clk_a or negedge rst_n)
        if (!rst_n) ref_a <= 2'b00;
        else if (en) ref_a <= d[1:0];
    always_ff @(posedge clk_b or negedge rst_n)
        if (!rst_n) ref_b <= 2'b00;
        else if (en) ref_b <= d[3:2];

    p_comb: assert property (@(posedge clk_a) comb == (d ^ q));
    p_a: assert property (@(posedge clk_a)
        rst_n && en |=> q[1:0] == ref_a && scoped_observed == ref_a);
    p_b: assert property (@(posedge clk_b) rst_n && en |=> q[3:2] == ref_b);
    c_exchange: cover property (@(posedge clk_a)
        rst_n && en && d[1:0] == 2'b10 ##1 q[1:0] == 2'b10);
endmodule
"""
    project = project_from(root, "generated_proc", rtl)
    for prop in ("p_comb", "p_a", "p_b"):
        proof = root / prop
        assert claim("dev-prove-events", project, "--property", prop, "--output-dir", proof,
                     cwd=root)["status"] == "PROVEN"
        assert claim("dev-verify-event-proof", project, "--property", prop, "--evidence-dir", proof,
                     cwd=root)["status"] == "PROOF_REVALIDATED"

    witness = root / "trace"
    assert claim("dev-check-events", project, "--property", "c_exchange", "--output-dir", witness,
                 "--frames", "2", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_exchange", "--evidence-dir", witness,
                 cwd=root)["status"] == "REVALIDATED"

    for name, edit, expected in (
        ("overlap", ("comb[i] = d[i] ^ q[i]", "comb[0] = d[i] ^ q[i]"), "packed bit offset 0"),
        ("latch", ("always_comb comb[i]", "always_comb if (en) comb[i]"),
         "not assigned on every control path"),
        ("gap", ("i < 4; i++", "i < 3; i++"), "missing packed bit offset 3"),
    ):
        broken = project_from(root, name, rtl.replace(*edit).replace("module generated_proc(", f"module {name}("))
        rejected = subprocess.run([SOURCE, "dev-check-events", broken, "--property", "p_comb",
                                   "--output-dir", root / f"{name}-result", "--frames", "1"], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and expected in rejected.stderr, rejected.stderr


def dynamic_packed_writes(cwd):
    root = cwd / "dynamic-packed-writes"
    root.mkdir()
    rtl = """
module runtime_write(input logic clk, choose, flag, input logic [5:0] flat,
    input logic signed [2:0] idx, input logic [1:0] data,
    output logic [1:3][1:0] comb, state,
    output logic [3:0] indexed_field);
    typedef struct packed {logic [1:0] value;} lane_t;
    lane_t [0:1] packed_rows;
    always_comb begin
        logic signed [2:0] adjusted;
        adjusted = idx;
        if (choose) adjusted = 3'sd2;
        comb = flat;
        comb[adjusted] = data;
        comb[-1] = 2'b11;
    end
    always_ff @(posedge clk) begin
        state <= flat;
        state[idx] <= data;
        state[3][0] <= flag;
    end
    always_comb begin
        packed_rows = flat[3:0];
        packed_rows[idx].value[choose] = flag;
    end
    assign indexed_field = packed_rows;
    p_comb: assert property (@(posedge clk) choose |-> comb == {flat[5:4], data, flat[1:0]});
    p_invalid: assert property (@(posedge clk) !choose && idx == -3'sd1 |-> comb == flat);
    p_field: assert property (@(posedge clk)
        idx == 3'sd0 && choose |-> indexed_field == {flag, flat[2:0]});
    p_seq: assert property (@(posedge clk)
        idx == 3'sd3 && data == 2'b11 && !flag && flat == 6'b101100 |=> state == 6'b101110);
    p_nba_invalid: assert property (@(posedge clk)
        idx == -3'sd1 && flag && flat == 6'b100000 |=> state == 6'b100001);
    c_async_data: cover property (@(posedge clk)
        idx == 3'sd1 && !choose && flag && flat[3:0] == 4'b0000 && indexed_field == 4'b0001);
endmodule
"""
    project = project_from(root, "runtime_write", rtl)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    for prop in ("p_comb", "p_invalid", "p_field", "p_seq", "p_nba_invalid"):
        proof = root / prop
        assert claim("dev-prove-events", project, "--property", prop, "--output-dir", proof,
                     cwd=root)["status"] == "PROVEN"
        assert claim("dev-verify-event-proof", project, "--property", prop, "--evidence-dir", proof,
                     cwd=root)["status"] == "PROOF_REVALIDATED"
    trace = root / "field-trace"
    assert claim("dev-check-events", project, "--property", "c_async_data", "--output-dir", trace,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_async_data", "--evidence-dir", trace,
                 cwd=root)["status"] == "REVALIDATED"

    broken = project_from(root, "runtime_latch", rtl.replace("module runtime_write(", "module runtime_latch(")
                          .replace("        comb = flat;\n", ""))
    with broken.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    rejected = subprocess.run([SOURCE, "dev-check-events", broken, "--property", "p_comb",
                               "--output-dir", root / "latch", "--frames", "1"], cwd=root,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "not assigned on every control path" in rejected.stderr, rejected.stderr


def undriven_packed_projection(cwd):
    root = cwd / "undriven-packed"
    root.mkdir()
    rtl = """
module sparse_child(input logic [1:0] d, output logic [3:0] q);
    assign q[3:2] = d;
endmodule
module sparse_top(input logic clk, input logic [1:0] d,
    output logic [3:0] x, y, output logic sample);
    sparse_child u0(.d(d), .q(x));
    sparse_child u1(.d(d), .q(y));
    always_ff @(posedge clk) sample <= x[0];
    p_driven: assert property (@(posedge clk) x[3:2] == d && y[3:2] == d);
    c_independent: cover property (@(posedge clk) d == 2'b11 && x == 4'b1100 && y == 4'b1111);
endmodule
"""
    profile = "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
    option = "option undriven_packed unconstrained\n"
    project = project_from(root, "sparse_top", rtl)
    strict = project.read_text(encoding="utf-8") + profile
    project.write_text(strict, encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-check-events", project, "--property", "p_driven",
                               "--output-dir", root / "strict", "--frames", "0"], cwd=root,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "missing packed bit offset 0" in rejected.stderr, rejected.stderr
    project.write_text(strict + option, encoding="utf-8")
    proof = root / "proof"
    report = claim("dev-prove-events", project, "--property", "p_driven", "--output-dir", proof, cwd=root)
    assert report["status"] == "PROVEN"
    assert {(item["signal"], item["offset"], item["width"]) for item in report["undriven_packed"]} == {
        ("u0.q", 0, 2), ("u1.q", 0, 2)
    }
    assert report["undriven_packed"][0]["input"] != report["undriven_packed"][1]["input"]
    reopened = claim("dev-verify-event-proof", project, "--property", "p_driven", "--evidence-dir", proof, cwd=root)
    assert reopened["status"] == "PROOF_REVALIDATED" and reopened["undriven_packed"] == report["undriven_packed"]
    trace = root / "trace"
    assert claim("dev-check-events", project, "--property", "c_independent", "--output-dir", trace,
                 "--frames", "0", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_independent", "--evidence-dir", trace,
                 cwd=root)["status"] == "REVALIDATED"
    schedule = trace / "witness.schedule"
    metadata = schedule.read_text(encoding="utf-8")
    assert 'undriven_packed "u0.q" 0 2 ' in metadata
    schedule.write_text(metadata.replace('undriven_packed "u0.q" 0 2 ', 'undriven_packed "u0.q" 1 1 '),
                        encoding="utf-8")
    assert claim("dev-verify-events", project, "--property", "c_independent", "--evidence-dir", trace,
                 cwd=root, code=2)["status"] == "REJECTED"

    invalid = project_from(root, "sparse_top", rtl)
    with invalid.open("a", encoding="utf-8") as manifest:
        manifest.write(option)
    bad_option = subprocess.run([SOURCE, "dev-check-events", invalid, "--property", "p_driven",
                                 "--output-dir", root / "wrong-profile", "--frames", "0"], cwd=root,
                                capture_output=True, encoding="utf-8", timeout=60)
    assert bad_option.returncode == 2 and "requires the event-mask synthesis profile" in bad_option.stderr


def event_induction_project(root):
    root.mkdir()
    project = project_from(root, "event_counter", """
module event_counter(input logic clk, clk_other, rst_n, en, output logic other_state);
    logic [15:0] cnt;
    logic hidden, exposed;
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            cnt <= '0;
            hidden <= 1'b0;
            exposed <= 1'b0;
        end else begin
            if (en) cnt <= cnt == 16'd999 ? '0 : cnt + 1'b1;
            hidden <= hidden;
            exposed <= hidden;
        end
    always_ff @(posedge clk_other) other_state <= en;
    p_range: assert property (@(posedge clk) disable iff (!rst_n) cnt < 16'd1000);
    p_exposed: assert property (@(posedge clk) disable iff (!rst_n) !exposed);
    p_bad_delay: assert property (@(posedge clk) disable iff (!rst_n) en |=> cnt == 16'hffff);
    c_exposed: cover property (@(posedge clk) disable iff (!rst_n) exposed);
endmodule
""")
    uninitialized = project.read_text(encoding="utf-8") + (
        "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    project.write_text(uninitialized, encoding="utf-8")
    return project, uninitialized


def event_k_induction(cwd):
    root = cwd / "event-k-induction"
    project, uninitialized = event_induction_project(root)

    def prove(property_name, evidence, k=1, code=0):
        return claim("dev-prove-events", project, "--engine", "induction", "--k", str(k),
                     "--property", property_name, "--output-dir", evidence, cwd=root, code=code)

    fail = root / "uninitialized"
    result = prove("p_range", fail)
    assert result["status"] == "FAIL" and result["witness_revalidated"], result
    assert claim("dev-verify-events", project, "--property", "p_range", "--evidence-dir", fail,
                 cwd=root)["status"] == "REVALIDATED"

    project.write_text(uninitialized + "reset rst_n active_low cycles 1 clock clk\nreset_step clk\n",
                       encoding="utf-8")
    proof = root / "proof"
    result = prove("p_range", proof)
    assert result["status"] == "PROVEN", result
    assert result["engine"] == "induction" and result["k"] == 1, result
    for artifact in ("event-induction.txt", "base.cnf", "base.q3adrat", "step.cnf", "step.q3adrat"):
        assert (proof / artifact).is_file(), artifact
    verified = claim("dev-verify-event-proof", project, "--property", "p_range", "--evidence-dir", proof,
                     cwd=root)
    assert verified["status"] == "PROOF_REVALIDATED", verified
    assert verified["certificate_model_sha256"] == result["certificate_model_sha256"]
    (proof / "step.q3adrat").write_bytes(b"invalid certificate\n")
    rejected = claim("dev-verify-event-proof", project, "--property", "p_range", "--evidence-dir", proof,
                     cwd=root, code=2)
    assert rejected["status"] == "REJECTED", rejected

    result = prove("p_exposed", root / "step-sat", code=1)
    assert result["status"] == "INCONCLUSIVE", result
    assert result["stop_detail"]["reason"] == "not_k_inductive", result

    result = prove("p_bad_delay", root / "temporal-fail", k=2)
    assert result["status"] == "FAIL" and result["witness_revalidated"], result
    assert result["global_step"] >= 1, result


def event_proof_portfolio(cwd):
    root = cwd / "event-proof-portfolio"
    project, uninitialized = event_induction_project(root)

    def prove(property_name, evidence, *options, code=0):
        return claim("dev-prove-events", project, "--engine", "portfolio", "--k", "1",
                     "--property", property_name, "--output-dir", evidence, *options, cwd=root, code=code)

    witness = root / "bounded-witness"
    failure = prove("p_range", witness, "--timeout-ms", "15000")
    assert failure["status"] == "FAIL" and failure["witness_revalidated"], failure
    assert failure["engine"] == "portfolio" and failure["resolved_engine"] == "bmc", failure
    assert failure["attempts"] == ["bmc"], failure
    assert claim("dev-verify-events", project, "--property", "p_range", "--evidence-dir", witness,
                 cwd=root)["status"] == "REVALIDATED"

    project.write_text(uninitialized + "reset rst_n active_low cycles 1 clock clk\nreset_step clk\n",
                       encoding="utf-8")
    for property_name, status, stages, marker in (
        ("p_range", "PROVEN", ["bmc", "induction"], "event-induction.txt"),
        ("p_exposed", "PROVEN", ["bmc", "induction", "pdr"], "invariant.txt"),
        ("c_exposed", "UNREACHABLE", ["bmc", "pdr"], "invariant.txt"),
    ):
        proof = root / property_name
        result = prove(property_name, proof)
        assert result["status"] == status and result["engine"] == "portfolio", result
        assert result["resolved_engine"] == stages[-1] and result["attempts"] == stages, result
        assert (proof / marker).is_file(), proof
        verified = claim("dev-verify-event-proof", project, "--property", property_name, "--evidence-dir", proof,
                         cwd=root)
        assert verified["status"] == "PROOF_REVALIDATED", verified
        assert verified["certificate_model_sha256"] == result["certificate_model_sha256"]

    limited = root / "limited-pdr"
    result = prove("p_exposed", limited, "--max-queries", "1", code=1)
    assert result["status"] == "RESOURCE_LIMIT" and result["engine"] == "portfolio", result
    assert result["attempts"] == ["bmc", "induction", "pdr"] and "resolved_engine" not in result, result
    assert result["stop_detail"]["reason"] == "search_queries" and not limited.exists(), result

    cancel = root / "cancel"
    cancel.write_text("cancel\n", encoding="utf-8")
    cancelled = root / "cancelled"
    result = prove("p_range", cancelled, "--cancel-file", cancel, code=1)
    assert result["status"] == "CANCELLED" and not cancelled.exists(), result


def declaration_initializers(cwd):
    root = cwd / "declaration-initializers"
    root.mkdir()
    source = """
module init_counter #(parameter int W = 8)(input logic clk, rst, en,
                                          output logic [7:0] q = 4'she, output logic flag = '1);
    logic [W-1:0] cnt = '0;
    logic [7:0] extended = -3'sd2;
    logic [3:0] cropped = 8'hb5;
    logic [W-1:0] filled = '1;
    always_ff @(posedge clk) begin
        if (rst) cnt <= '0;
        else if (en) cnt <= (cnt == 8'd5) ? '0 : cnt + 1'b1;
        extended <= extended;
        cropped <= cropped;
        filled <= filled;
        q <= q;
        flag <= flag;
    end
    p_range: assert property (@(posedge clk) cnt < 8'd6);
    p_bits: assert property (@(posedge clk) extended == 8'hfe && cropped == 4'h5 && filled == 8'hff
        && q == 8'hfe && flag);
endmodule
"""
    project = project_from(root, "init_counter", source)
    manifest = project.read_text(encoding="utf-8") + "option profile Q3A-P0-R0.10\n"
    project.write_text(manifest, encoding="utf-8")
    for name in ("p_range", "p_bits"):
        evidence = root / name
        result = claim("prove", project, "--engine", "pdr", "--property", name,
                       "--evidence-dir", evidence, cwd=root)
        assert result["status"] == "PROVEN", result
        assert "Q3A_PDR_CERTIFICATE VERIFIED" in run(
            "verify-pdr", project, "--property", name, "--evidence-dir", evidence, cwd=root)

    rtl = root / "init_counter.sv"
    rtl.write_text(source.replace("cnt = '0", "cnt = 8'd6"), encoding="utf-8")
    witness = root / "initial-failure"
    result = claim("prove", project, "--engine", "bmc", "--property", "p_range", "--frames", "0",
                   "--bundle-dir", witness, cwd=root)
    assert result["status"] == "BOUNDED_FAIL", result
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", witness, "--require-source-model", cwd=root)

    def rejects(label, diagnostic):
        command = (SOURCE, "prove", project, "--engine", "pdr", "--property", "p_range",
                   "--evidence-dir", root / label)
        rejected = subprocess.run(command, cwd=root, capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stdout + rejected.stderr, rejected
        result = json.loads(rejected.stdout)
        assert result["status"] in {"SETUP_ERROR", "ELABORATION_ERROR", "UNSUPPORTED"}, result
        assert not (root / label).exists()

    rtl.write_text(source, encoding="utf-8")
    project.write_text(manifest + "initial cnt 0\n", encoding="utf-8")
    rejects("duplicate-initial", "frame-zero constraint: cnt")
    project.write_text(manifest, encoding="utf-8")
    rtl.write_text(source.replace("cnt = '0", "cnt = en"), encoding="utf-8")
    rejects("nonconstant-initial", "constant expression references unresolved name 'en'")
    rtl.write_text(source.replace("    logic [3:0] cropped", "    logic not_state = '0;\n    logic [3:0] cropped"),
                   encoding="utf-8")
    rejects("nonstate-initial", "declaration initializer requires a sequential state variable: not_state")

    event = project_from(root, "init_event", """
module init_child(input logic clk, rst_n, output logic q = 1'b1, output logic kept, captured);
    logic retained = 1'b1;
    assign kept = retained;
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= q;
    always_ff @(posedge clk) begin
        retained <= retained;
        captured <= q;
    end
endmodule
module init_event(input logic clk, rst_n);
    logic q, kept, captured;
    init_child u_child (.clk(clk), .rst_n(rst_n), .q(q), .kept(kept), .captured(captured));
    p_retained: assert property (@(posedge clk) kept);
    p_before_reset: assert property (@(posedge clk) q);
    p_after_reset: assert property (@(posedge clk) !q && kept);
    p_preimage: assert property (@(posedge clk) captured);
endmodule
""")
    event_manifest = event.read_text(encoding="utf-8") + (
        "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    event.write_text(event_manifest, encoding="utf-8")
    before = claim("dev-check-events", event, "--property", "p_before_reset", "--frames", "0",
                   "--output-dir", root / "before-reset", cwd=root, code=1)
    assert before["bounded_status"] == "BOUNDED_PASS", before
    startup_manifest = event_manifest + "reset rst_n active_low cycles 1 clock clk\nreset_step clk\n"
    for label, extra_manifest, options in (
        ("startup-full", "", ()),
        ("startup-sliced", "option startup_image sliced-v1\n", ("--model", "cone")),
    ):
        event.write_text(startup_manifest + extra_manifest, encoding="utf-8")
        after = claim("dev-check-events", event, "--property", "p_preimage", "--frames", "0",
                      "--output-dir", root / label, *options, cwd=root, code=1)
        assert after["bounded_status"] == "BOUNDED_PASS", after
    event.write_text(startup_manifest, encoding="utf-8")
    for label in ("p_after_reset", "p_retained"):
        proof = root / label
        result = claim("dev-prove-events", event, "--property", label, "--output-dir", proof, cwd=root)
        assert result["status"] == "PROVEN", result
        result = claim("dev-verify-event-proof", event, "--property", label, "--evidence-dir", proof, cwd=root)
        assert result["status"] == "PROOF_REVALIDATED", result


def event_pdr_invariant_seed(cwd):
    root = cwd / "event-pdr-invariant-seed"
    root.mkdir()
    original = """
module seed_top(input logic clk, enable, output logic spare);
    logic held;
    always_ff @(posedge clk) held <= held;
    assign spare = enable;
    p_safe: assert property (@(posedge clk) !held);
    c_unreachable: cover property (@(posedge clk) held != '0);
endmodule
"""
    revised = original.replace(
        "    assign spare = enable;\n", ""
    ).replace(
        "    always_ff @(posedge clk) held <= held;",
        "    always_ff @(posedge clk) spare <= enable;\n"
        "    always_ff @(posedge clk) held <= held & 1'b1;",
    )
    project = project_from(root, "seed_top", original)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\ninitial held 0\n")
    rtl = root / "seed_top.sv"

    def prove(directory, *options, property_name="p_safe"):
        return claim("dev-prove-events", project, "--property", property_name, "--output-dir", directory,
                     *options, cwd=root)

    def verify(directory, code=0, property_name="p_safe"):
        return claim("dev-verify-event-proof", project, "--property", property_name, "--evidence-dir", directory,
                     cwd=root, code=code)

    def check_bmc(directory, seed, frames, code=1):
        return claim("dev-check-events", project, "--property", "p_safe", "--output-dir", directory,
                     "--frames", str(frames), "--search", "incremental", "--seed-invariant", seed,
                     cwd=root, code=code)

    seed = root / "previous"
    baseline = prove(seed)
    assert baseline["status"] == "PROVEN" and verify(seed)["status"] == "PROOF_REVALIDATED", baseline
    cover_seed = root / "previous-cover"
    assert prove(cover_seed, property_name="c_unreachable")["status"] == "UNREACHABLE"

    rtl.write_text(revised, encoding="utf-8")
    assert verify(seed, code=2)["status"] == "REJECTED"
    fresh = root / "fresh"
    accepted = prove(fresh, "--seed-invariant", seed, "--max-queries", "1")
    assert accepted["status"] == "PROVEN" and accepted["invariant_seed"]["status"] == "ACCEPTED", accepted
    assert accepted["certificate_model_sha256"] != baseline["certificate_model_sha256"], accepted
    checked = verify(fresh)
    assert checked["status"] == "PROOF_REVALIDATED", checked
    assert checked["certificate_model_sha256"] == accepted["certificate_model_sha256"], checked

    bounded_dir = root / "bounded-seed"
    bounded = check_bmc(bounded_dir, seed, frames=2)
    assert bounded["invariant_seed"]["status"] == "ACCEPTED", bounded
    assert bounded["bounded_status"] == "BOUNDED_PASS" and bounded["global_frames"] == 3, bounded
    assert bounded["incremental_bmc"]["invariant_closed_goals"] == 3, bounded
    assert not bounded_dir.exists(), bounded

    fresh_cover = root / "fresh-cover"
    accepted_cover = prove(fresh_cover, "--seed-invariant", cover_seed, "--max-queries", "1",
                           property_name="c_unreachable")
    assert accepted_cover["status"] == "UNREACHABLE", accepted_cover
    assert accepted_cover["invariant_seed"]["status"] == "ACCEPTED", accepted_cover
    assert verify(fresh_cover, property_name="c_unreachable")["status"] == "PROOF_REVALIDATED"

    legacy = root / "legacy"
    legacy.mkdir()
    for artifact in seed.iterdir():
        if artifact.name in {"invariant.txt", "run-configuration.json"} or artifact.suffix in {".cnf", ".q3adrat"}:
            shutil.copyfile(artifact, legacy / artifact.name)
    fallback = prove(root / "legacy-fallback", "--seed-invariant", legacy)
    assert fallback["status"] == "PROVEN" and fallback["invariant_seed"]["status"] == "UNAVAILABLE", fallback

    missing = check_bmc(root / "bounded-legacy", legacy, frames=2)
    assert missing["bounded_status"] == "BOUNDED_PASS" and missing["invariant_seed"]["status"] == "UNAVAILABLE", missing
    assert missing["incremental_bmc"]["invariant_closed_goals"] == 0, missing

    rtl.write_text(revised.replace("logic held;", "logic [1:0] held;"), encoding="utf-8")
    resized = root / "resized"
    fallback = prove(resized, "--seed-invariant", seed)
    assert fallback["status"] == "PROVEN" and fallback["invariant_seed"]["status"] == "UNAVAILABLE", fallback
    assert verify(resized)["status"] == "PROOF_REVALIDATED"

    rtl.write_text(revised.replace("held <= held & 1'b1;", "held <= enable;"), encoding="utf-8")
    witness = root / "unsafe"
    failure = prove(witness, "--seed-invariant", seed)
    assert failure["status"] == "FAIL" and failure["invariant_seed"]["status"] == "REJECTED", failure
    assert failure["witness_revalidated"] and not (witness / "invariant.txt").exists(), failure
    assert claim("dev-verify-events", project, "--property", "p_safe", "--evidence-dir", witness,
                 cwd=root)["status"] == "REVALIDATED"

    bounded_witness = root / "unsafe-bounded"
    bounded_failure = check_bmc(bounded_witness, seed, frames=2, code=0)
    assert bounded_failure["status"] == "FAIL" and bounded_failure["invariant_seed"]["status"] == "REJECTED", bounded_failure
    assert bounded_failure["witness_revalidated"] and bounded_failure["incremental_bmc"]["invariant_closed_goals"] == 0
    assert claim("dev-verify-events", project, "--property", "p_safe", "--evidence-dir", bounded_witness,
                 cwd=root)["status"] == "REVALIDATED"

    source_with_temporal_assumption = rtl.read_text(encoding="utf-8").replace(
        "endmodule", "    a_clear: assume property (@(posedge clk) held |=> !held);\nendmodule")
    rtl.write_text(source_with_temporal_assumption, encoding="utf-8")
    boundary_witness = root / "pending-seed-assumption"
    pending = check_bmc(boundary_witness, seed, frames=1)
    assert pending["status"] == "WITNESS_PENDING_ASSUMPTION" and pending["witness_revalidated"], pending
    assert pending["invariant_seed"]["status"] == "UNAVAILABLE", pending
    assert claim("dev-verify-events", project, "--property", "p_safe", "--evidence-dir", boundary_witness,
                 cwd=root, code=1)["status"] == "WITNESS_PENDING_ASSUMPTION"


def incremental_event_bmc(cwd):
    root = cwd / "incremental-event-bmc"
    root.mkdir()
    project = project_from(root, "incremental_counter", """
module incremental_counter(input logic clk);
    logic [2:0] q;
    always_ff @(posedge clk) q <= q + 3'd1;
    p_next: assert property (@(posedge clk) q == 3'd0 |=> q == 3'd1);
    p_bad: assert property (@(posedge clk) q == 3'd2 |=> q == 3'd4);
    c_hit: cover property (@(posedge clk) q == 3'd2 ##1 q == 3'd3);
endmodule
""")
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\ninitial q 0\n")

    for name, options in (("default", ()), ("incremental", ("--search", "incremental")),
                          ("cone", ("--search", "incremental", "--model", "cone"))):
        clean_dir = root / f"clean-{name}"
        clean = claim("dev-check-events", project, "--property", "p_next", "--frames", "6",
                      "--output-dir", clean_dir, *options, cwd=root, code=1)
        assert clean["bounded_status"] == "BOUNDED_PASS", clean
        assert clean["status"] == "BOUNDED_INCOMPLETE" and clean["stop_detail"]["reason"] == "pending_boundary", clean
        if name != "default":
            assert clean["search"] == "incremental", clean
            sweep = clean["incremental_bmc"]
            assert sweep["encoded_transitions"] == 6 and sweep["prefix_queries"] > 0, clean
        assert not clean_dir.exists(), clean_dir

        for property_name, status in (("p_bad", "FAIL"), ("c_hit", "COVERED")):
            witness = root / f"{property_name}-{name}"
            result = claim("dev-check-events", project, "--property", property_name, "--frames", "6",
                           "--output-dir", witness, *options, cwd=root)
            assert result["status"] == status and result["witness_revalidated"], result
            reopened = claim("dev-verify-events", project, "--property", property_name, "--evidence-dir",
                             witness, cwd=root)
            assert reopened["status"] == "REVALIDATED" and reopened["global_step"] == result["global_step"], reopened

        blocked = root / f"no-clock-{name}"
        missed = claim("dev-check-events", project, "--property", "c_hit", "--frames", "6",
                       "--cover-input-pattern", "clk=0000000", "--output-dir", blocked, *options, cwd=root, code=1)
        assert missed["status"] == "PATTERN_MISS" and not blocked.exists(), missed
        assert missed["stop_detail"]["reason"] == "input_pattern_miss", missed

    timed = claim("dev-check-events", project, "--property", "p_next", "--frames", "10000",
                  "--search", "incremental", "--timeout-ms", "1", "--output-dir", root / "timed",
                  cwd=root, code=1)
    assert timed["status"] == "TIMEOUT" and not (root / "timed").exists(), timed
    stop = timed["stop_detail"]
    assert stop["reason"] == "wall_time" and stop["reached"] >= stop["limit"] == 1 and stop["unit"] == "ms", timed

    distinct = claim("dev-check-events", project, "--property", "p_next", "--frames", "6",
                     "--search", "incremental", "--exit-codes", "distinct",
                     "--output-dir", root / "distinct", cwd=root, code=4)
    assert distinct["bounded_status"] == "BOUNDED_PASS" and distinct["exit_code"] == 4, distinct
    assert distinct["stop_detail"]["reason"] == "pending_boundary", distinct

    source = root / "incremental_counter.sv"
    source.write_text(source.read_text(encoding="utf-8").replace(
        "endmodule", "    a_next: assume property (@(posedge clk) q == 3'd3 |=> q == 3'd4);\nendmodule"),
        encoding="utf-8")
    pending = root / "pending-assumption"
    result = claim("dev-check-events", project, "--property", "p_bad", "--frames", "3", "--search", "incremental",
                   "--output-dir", pending, cwd=root, code=1)
    assert result["status"] == "WITNESS_PENDING_ASSUMPTION" and result["witness_revalidated"], result
    assert result["stop_detail"]["reason"] == "pending_assumption", result
    reopened = claim("dev-verify-events", project, "--property", "p_bad", "--evidence-dir", pending,
                     cwd=root, code=1)
    assert reopened["status"] == "WITNESS_PENDING_ASSUMPTION" and reopened["global_step"] == result["global_step"], reopened
    assert reopened["stop_detail"]["reason"] == "pending_assumption", reopened


def development_profile_diagnostics(cwd):
    root = cwd / "development-diagnostics"
    root.mkdir()
    missing = root / "missing.q3a"
    for command, options, stage in (
        ("dev-prove-memory", ("--property", "p", "--output-dir", root / "evidence", "--max-cells", "4"),
         "memory_proof"),
        ("dev-check-liveness", ("--property", "p"), "liveness"),
        ("dev-lower-four-state", (), "four_state_model"),
        ("dev-eval-four-state", (), "four_state_eval"),
        ("dev-prove-four-state", ("--property", "p", "--evidence-dir", root / "evidence", "--steps", "1"),
         "four_state_query"),
    ):
        result = claim(command, missing, *options, cwd=root, code=2)
        assert result["status"] == "REJECTED", result
        assert result["stop_detail"] == {"stage": stage, "reason": "rejected_input"}, result
        diagnostic, = result["diagnostics"]
        assert diagnostic["severity"] == "error" and diagnostic["message"], result


def product_comb_unpacked_arrays(cwd):
    root = cwd / "product-comb-unpacked-array"
    root.mkdir()
    project = project_from(root, "array_chain", """
module array_chain(input logic clk, input logic [7:0] data, output logic [7:0] q);
    logic [7:0] stage [2:0];
    always_comb begin
        stage[0] = data;
        for (int i = 0; i < 2; i++)
            stage[i + 1] = stage[i] + 8'd3;
    end
    always_ff @(posedge clk) q <= stage[2];
    c_sum: cover property (@(posedge clk) data == 8'd7 ##1 q == 8'd13);
    p_sum: assert property (@(posedge clk) data == 8'd7 |=> q == 8'd13);
endmodule
""")
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-P0-R0.10\n")
    witness = root / "sum-witness"
    hit = claim("prove", project, "--engine", "bmc", "--property", "c_sum", "--frames", "2",
                "--bundle-dir", witness, cwd=root)
    assert hit["status"] == "COVERED", hit
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", witness, "--require-source-model", cwd=root)
    proof = root / "sum-proof"
    safe = claim("prove", project, "--engine", "pdr", "--property", "p_sum",
                 "--evidence-dir", proof, cwd=root)
    assert safe["status"] == "PROVEN", safe
    assert "Q3A_PDR_CERTIFICATE VERIFIED" in run(
        "verify-pdr", project, "--property", "p_sum", "--evidence-dir", proof, cwd=root)
    bounded = claim("prove", project, "--engine", "bmc", "--property", "p_sum", "--frames", "2",
                    "--exit-codes", "distinct", cwd=root, code=4)
    assert bounded["status"] == "BOUNDED_PASS" and bounded["exit_code"] == 4, bounded
    sweep = run("bmc-sweep", project, "--property", "p_sum", "--frames", "2",
                "--exit-codes", "distinct", cwd=root, code=4)
    for row in map(json.loads, sweep.splitlines()):
        assert row["status"] == "BOUNDED_PASS" and row["exit_code"] == 4, row
    miss = claim("bmc-sweep", project, "--property", "c_sum", "--frames", "0", cwd=root, code=1)
    assert miss["stop_detail"]["reason"] == "no_witness_in_bound", miss
    for command in (("prove", project, "--engine", "bmc"), ("bmc-sweep", project)):
        rejected = claim(*command, "--property", "missing", "--frames", "0", cwd=root, code=2)
        assert rejected["stop_detail"]["reason"] == "rejected_input", rejected
        assert "unknown assertion or cover" in rejected["diagnostics"][0]["message"], rejected

    rtl = root / "array_chain.sv"
    source = rtl.read_text(encoding="utf-8")
    start, end = source.index("    always_comb"), source.index("    always_ff")
    continuous = source[:start].replace("logic [7:0] stage", "wire [7:0] stage") + """
    assign stage[0] = data;
    assign stage[1] = stage[0] + 8'd3;
    assign stage[2] = stage[1] + 8'd3;
""" + source[end:]
    rtl.write_text(continuous, encoding="utf-8")
    assigned = root / "assign-proof"
    assert claim("prove", project, "--engine", "pdr", "--property", "p_sum",
                 "--evidence-dir", assigned, cwd=root)["status"] == "PROVEN"
    assert "Q3A_PDR_CERTIFICATE VERIFIED" in run(
        "verify-pdr", project, "--property", "p_sum", "--evidence-dir", assigned, cwd=root)
    rtl.write_text(continuous.replace("assign stage[0] = data;", "assign stage[0] = stage[2];"), encoding="utf-8")
    feedback = claim("prove", project, "--engine", "bmc", "--property", "p_sum",
                     "--frames", "2", cwd=root, code=2)
    assert "combinational dependency cycle" in feedback["diagnostics"][0]["message"], feedback


def compact_event_certificates(cwd):
    root = cwd / "compact-event-cnf"
    root.mkdir()
    project = project_from(root, "compact_cnf", """
module compact_cnf(input logic clk, en, input logic [7:0] a, b,
    output logic [7:0] e, f, q, output logic [15:0] saved);
    assign e = (a ^ b) & (a ^ b);
    assign f = ~(~(b ^ a) | 8'b0);
    assign q = en ? (a ^ b) : ~(~a ^ b);
    always_ff @(posedge clk) saved <= en ? {a, q} : 16'b0;
    p_values: assert property (@(posedge clk) e == f && f == q);
    p_saved: assert property (@(posedge clk) !en |=> !saved[0]);
    p_injected: assert property (@(posedge clk) !en |=> saved[0]);
    c_set: cover property (@(posedge clk) !en && a == 8'h01 && b == 8'h00 && q == 8'h01);
endmodule
""")
    direct_text = project.read_text(encoding="utf-8") + \
        "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
    project.write_text(direct_text, encoding="utf-8")
    direct = root / "direct"
    comp = root / "compact"
    prop = "p_values"
    legacy = claim("dev-prove-events", project, "--property", prop, "--output-dir", direct, cwd=root)
    assert legacy["status"] == "PROVEN" and "cnf_encoding" not in legacy
    option = "option event_cnf compact-v1\n"
    project.write_text(direct_text + option, encoding="utf-8")
    folded = claim("dev-prove-events", project, "--property", prop, "--output-dir", comp, cwd=root)
    assert folded["status"] == "PROVEN" and folded["cnf_encoding"] == "compact-v1"
    assert folded["certificate_model_sha256"] != legacy["certificate_model_sha256"]
    for name in ("initiation", "consecution", "safety"):
        def counts(folder):
            return [int(field) for field in (folder / f"{name}.cnf").read_text(
                encoding="utf-8").splitlines()[0].split()[2:]]
        assert all(a < b for a, b in zip(counts(comp), counts(direct))), name
    assert claim("dev-verify-event-proof", project, "--property", prop, "--evidence-dir", comp,
                 cwd=root)["status"] == "PROOF_REVALIDATED"
    projected = root / "projected"
    assert claim("dev-prove-events", project, "--property", "p_saved", "--output-dir", projected,
                 cwd=root)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_saved",
                 "--evidence-dir", projected, cwd=root)["status"] == "PROOF_REVALIDATED"
    failure = root / "projected-failure"
    assert claim("dev-prove-events", project, "--property", "p_injected", "--output-dir", failure,
                 cwd=root)["status"] == "FAIL"
    assert claim("dev-verify-events", project, "--property", "p_injected",
                 "--evidence-dir", failure, cwd=root)["status"] == "REVALIDATED"
    trace = root / "trace"
    assert claim("dev-check-events", project, "--property", "c_set", "--output-dir", trace,
                 "--frames", "0", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_set", "--evidence-dir", trace,
                 cwd=root)["status"] == "REVALIDATED"
    project.write_text(direct_text, encoding="utf-8")
    assert claim("dev-verify-event-proof", project, "--property", prop, "--evidence-dir", direct,
                 cwd=root)["status"] == "PROOF_REVALIDATED"
    assert claim("dev-verify-event-proof", project, "--property", prop, "--evidence-dir", comp,
                 cwd=root, code=2)["status"] == "REJECTED"
    project.write_text(direct_text.replace("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n", "") +
                       option, encoding="utf-8")
    invalid = subprocess.run([SOURCE, "dev-check-events", project, "--property", prop,
                              "--output-dir", root / "wrong", "--frames", "0"], cwd=root,
                             capture_output=True, encoding="utf-8", timeout=60)
    assert invalid.returncode == 2 and "requires the event-mask synthesis profile" in invalid.stderr


def canonical_parity_certificates(cwd):
    root = cwd / "canonical-parity"
    root.mkdir()
    project = project_from(root, "parity_chain", """
module parity_leaf(input logic [15:0] data, output logic parity);
    assign parity = ^data;
endmodule
module parity_chain(input logic clk, flip, input logic [15:0] data);
    logic expected, checked, delayed;
    logic [15:0] changed;
    assign checked = ^changed ^ expected;
    assign changed = data ^ {15'b0, flip};
    parity_leaf leaf(.data(data), .parity(expected));
    always_ff @(posedge clk) delayed <= checked;
    p_now: assert property (@(posedge clk) checked == flip);
    p_delayed: assert property (@(posedge clk) flip |=> delayed);
    p_false: assert property (@(posedge clk) checked != flip);
    c_flip: cover property (@(posedge clk) flip && checked && data == 16'h1234);
endmodule
""")
    manifest = project.read_text(encoding="utf-8") + "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
    project.write_text(manifest + "option event_cnf compact-v2\n", encoding="utf-8")
    for prop in ("p_now", "p_delayed"):
        evidence = root / prop
        proof = claim("dev-prove-events", project, "--property", prop, "--output-dir", evidence, cwd=root)
        assert proof["status"] == "PROVEN" and proof["cnf_encoding"] == "compact-v2", proof
        assert claim("dev-verify-event-proof", project, "--property", prop, "--evidence-dir", evidence,
                     cwd=root)["status"] == "PROOF_REVALIDATED"
    failure = root / "failure"
    assert claim("dev-prove-events", project, "--property", "p_false", "--output-dir", failure,
                 cwd=root)["status"] == "FAIL"
    assert claim("dev-verify-events", project, "--property", "p_false", "--evidence-dir", failure,
                 cwd=root)["status"] == "REVALIDATED"
    cover = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_flip", "--output-dir", cover,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_flip", "--evidence-dir", cover,
                 cwd=root)["status"] == "REVALIDATED"
    project.write_text(manifest + "option event_cnf compact-v1\n", encoding="utf-8")
    assert claim("dev-verify-event-proof", project, "--property", "p_now", "--evidence-dir", root / "p_now",
                 cwd=root, code=2)["status"] == "REJECTED"




def compact_long_event_window(cwd):
    root = cwd / "long-event-window"
    root.mkdir()
    project = project_from(root, "long_window", """
module long_window(input logic clk, rst_n, a, b);
    logic q, in_value, alias_q, inverted_q, constant_bit;
    assign in_value = a ^ b;
    assign alias_q = q;
    assign inverted_q = !q;
    assign constant_bit = 1'b1;
    always_ff @(posedge clk) q <= rst_n && in_value;
    a_inputs: assume property (@(posedge clk) !(a && b));
    p_alias: assert property (@(posedge clk) alias_q == !inverted_q && constant_bit);
    p_wrong: assert property (@(posedge clk) !alias_q);
    c_path: cover property (@(posedge clk)
        !rst_n ##1 rst_n && in_value && inverted_q ##1 alias_q && !inverted_q);
endmodule
""")
    with project.open("a", encoding="utf-8") as options:
        options.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                      "option event_cnf compact-v3\n")
    for count in (127, 128):
        assert claim("dev-check-events", project, "--property", "p_alias",
                     "--output-dir", root / f"pass-{count}", "--frames", str(count), cwd=root,
                     code=1)["status"] == "BOUNDED_COMPLETE"
        for prop, expected in (("c_path", "COVERED"), ("p_wrong", "FAIL")):
            evidence = root / f"{prop}-{count}"
            outcome = claim("dev-check-events", project, "--property", prop,
                            "--output-dir", evidence, "--frames", str(count), cwd=root)
            assert outcome["status"] == expected and outcome["witness_revalidated"]
            assert claim("dev-verify-events", project, "--property", prop, "--evidence-dir", evidence,
                         cwd=root)["status"] == "REVALIDATED"



def compact_long_cover_monitor(cwd):
    root = cwd / "compact-long-cover"
    root.mkdir()
    project = project_from(root, "window_age", """
module window_age(input logic clk, rst_n, start);
    logic q;
    always_ff @(posedge clk) q <= rst_n && start;
    c_long: cover property (@(posedge clk) !rst_n ##[1:160] rst_n && q);
endmodule
""")
    profile = project.read_text(encoding="utf-8") + "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
    project.write_text(profile + "option event_cnf compact-v3\n", encoding="utf-8")
    args = ("dev-check-events", project, "--property", "c_long",
            "--output-dir", root / "cover", "--frames", "5")
    assert claim(*args, cwd=root, code=2)["status"] == "REJECTED"
    for encoding in ("compact-v4", "compact-v5"):
        project.write_text(profile + f"option event_cnf {encoding}\n", encoding="utf-8")
        evidence = root / encoding
        result = claim("dev-check-events", project, "--property", "c_long",
                       "--output-dir", evidence, "--frames", "5", cwd=root)
        assert result["status"] == "COVERED" and result["witness_revalidated"]
        assert 2 <= result["domain_sample"] <= 5
        assert claim("dev-verify-events", project, "--property", "c_long",
                     "--evidence-dir", evidence, cwd=root)["status"] == "REVALIDATED"


def specialized_safety_certificates(cwd):
    root = cwd / "specialized-safety"
    root.mkdir()
    project = project_from(root, "specialized", """
module specialized(input logic clk, input logic [2:0] op, input logic [7:0] data);
    logic [7:0] result;
    logic observed;
    assign result = op == 3'd2 ? data : ~data;
    always_ff @(posedge clk) observed <= result[0];
    p_good: assert property (@(posedge clk) op == 3'd2 |-> result == data);
    p_wrong: assert property (@(posedge clk) 3'd2 == op |-> result != data);
    p_disjunction: assert property (@(posedge clk)
        (op == 3'd2 || op == 3'd3) |-> result == data);
    p_next: assert property (@(posedge clk) op == 3'd2 |=> result == data);
    c_other: cover property (@(posedge clk) op == 3'd3 && data == 8'h21);
endmodule
""")
    base = project.read_text(encoding="utf-8") + "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
    for encoding in ("compact-v2", "compact-v3"):
        project.write_text(base + f"option event_cnf {encoding}\n", encoding="utf-8")
        evidence = root / encoding
        proof = claim("dev-prove-events", project, "--property", "p_good",
                      "--output-dir", evidence, cwd=root)
        assert proof["status"] == "PROVEN" and proof["cnf_encoding"] == encoding
        assert claim("dev-verify-event-proof", project, "--property", "p_good",
                     "--evidence-dir", evidence, cwd=root)["status"] == "PROOF_REVALIDATED"
    for name in ("initiation", "consecution", "safety"):
        previous = (root / "compact-v2" / f"{name}.cnf").read_bytes()
        current = (root / "compact-v3" / f"{name}.cnf").read_bytes()
        assert (previous == current) == (name != "safety"), name
    assert claim("dev-verify-event-proof", project, "--property", "p_good",
                 "--evidence-dir", root / "compact-v2", cwd=root, code=2)["status"] == "REJECTED"

    for prop in ("p_wrong", "p_disjunction", "p_next"):
        evidence = root / prop
        outcome = claim("dev-prove-events", project, "--property", prop,
                        "--output-dir", evidence, cwd=root)
        assert outcome["status"] == "FAIL" and outcome["witness_revalidated"]
        assert claim("dev-verify-events", project, "--property", prop,
                     "--evidence-dir", evidence, cwd=root)["status"] == "REVALIDATED"

    evidence = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_other",
                 "--output-dir", evidence, "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_other",
                 "--evidence-dir", evidence, cwd=root)["status"] == "REVALIDATED"


def extended(cwd):
    memory = project_from(cwd, "mem", """
module mem(input logic clk, re, we, input logic [1:0] ra, wa, din,
           output logic [1:0] dout);
    logic [1:0] words [3:0];
    always_ff @(posedge clk) begin
        if (re) dout <= words[ra];
        if (we) words[wa] <= din;
    end
    p_hold: assert property (@(posedge clk) !re |=> (dout == $past(dout)));
endmodule
""")
    saved = cwd / "memory-proof"
    assert claim("dev-prove-memory", memory, "--property", "p_hold", "--output-dir", saved,
                 "--max-cells", "4", cwd=cwd)["status"] == "PROVEN"
    assert claim("dev-verify-memory", memory, "--property", "p_hold", "--evidence-dir", saved,
                 "--max-cells", "4", cwd=cwd)["status"] == "REVALIDATED"
    events = project_from(cwd, "event_cli", """
module event_cli(input logic clk_a, clk_b, data, output logic x, y);
    always_ff @(posedge clk_a) begin x <= data; end
    always_ff @(posedge clk_b) begin y <= data; end
    c_hit: cover property (@(posedge clk_b) 1'b1);
endmodule
""")
    saved = cwd / "event-witness"
    assert claim("dev-check-events", events, "--property", "c_hit", "--output-dir", saved,
                 "--frames", "0", cwd=cwd)["status"] == "COVERED"
    reopened = claim("dev-verify-events", events, "--property", "c_hit", "--evidence-dir", saved, cwd=cwd)
    assert reopened["status"] == "REVALIDATED" and reopened["domain"] == "clk_b"
    liveness = project_from(cwd, "liveness_demo", """
module liveness_demo(input logic clk, request, grant, output logic response);
    logic active, pending;
    assign response = active && grant;
    assign active = pending || request;
    always_ff @(posedge clk) begin
        pending <= active && !grant;
    end
endmodule
""")
    args = ("dev-check-liveness", liveness, "--request", "request", "--response", "response")
    failed = claim(*args, cwd=cwd)
    fair = claim(*args, "--justice", "grant", cwd=cwd)
    assert failed["status"] == "VIOLATION" and failed["checked_graph_evidence"]
    assert fair["status"] == "NO_VIOLATION" and fair["checked_graph_evidence"]
    assert failed["model_sha256"] == fair["model_sha256"]


def packed_aliases(cwd):
    project = project_from(cwd, "packed_aliases", """
typedef bit signed [3:0] input_word;
module packed_aliases #(parameter integer W = 4)
    (input logic clk, input input_word a, output logic y);
    typedef logic signed [W-1:0] packed_word;
    typedef packed_word signed_word;
    signed_word target;
    logic signed [W-1:0] reference;
    logic reference_negative;
    assign target = a;
    assign reference = a;
    assign y = target < 0;
    assign reference_negative = reference < 0;
    p_same: assert property (@(posedge clk) y == reference_negative);
    p_sign: assert property (@(posedge clk) y == a[W-1]);
    p_false: assert property (@(posedge clk) y != a[W-1]);
endmodule
""")
    args = ("prove", project, "--engine", "bmc", "--property")
    assert claim(*args, "p_same", "--frames", "2", cwd=cwd, code=1)["status"] == "BOUNDED_PASS"
    assert claim(*args, "p_sign", "--frames", "2", cwd=cwd, code=1)["status"] == "BOUNDED_PASS"
    bundle = cwd / "packed-alias-witness"
    assert claim(*args, "p_false", "--frames", "2", "--bundle-dir", bundle, cwd=cwd)["status"] == "BOUNDED_FAIL"
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", bundle, "--require-source-model", cwd=cwd)


def reject_bad_packed_alias(cwd):
    project = project_from(cwd, "bad_packed_alias", """
module bad_packed_alias(input logic clk, a, output logic y);
    typedef logic data_t;
    typedef bit data_t;
    assign y = a;
    p_check: assert property (@(posedge clk) y == a);
endmodule
""")
    result = subprocess.run(
        [SOURCE, "prove", project, "--engine", "bmc", "--property", "p_check", "--frames", "2"],
        cwd=cwd, capture_output=True, encoding="utf-8", timeout=60)
    assert result.returncode == 2 and json.loads(result.stdout)["status"] == "SETUP_ERROR"
    assert "duplicate or reserved packed type alias 'data_t'" in result.stderr


def procedural_for(cwd):
    project = project_from(cwd, "procedural_for", """
module procedural_for #(parameter integer W = 4)
    (input logic clk, en, input logic [W-1:0] a,
     output logic [0:W-1] y, output logic [W-1:0] q);
    logic [W-1:0] reference_q;
    always_comb begin
        for (int i = 0; i < W; i++) begin
            y[i] = a[W-1-i];
        end
        if (en) y[0:1] = a[1:0];
        y[2] = y[1];
    end
    logic [W-1:0] reference_y;
    assign reference_y = en ? {a[1:0], a[0], a[0]} : {a[3:2], a[2], a[0]};
    always_ff @(posedge clk) begin
        if (en) begin
            for (int i = W-1; i >= 0; i = i-1) begin
                q[i] <= a[i];
            end
            q[1:0] <= a[3:2];
        end
    end
    always_ff @(posedge clk) begin
        if (en) reference_q <= {a[3:2], a[3:2]};
    end
    p_comb: assert property (@(posedge clk) y == reference_y);
    p_seq: assert property (@(posedge clk) en |=> q == reference_q);
    p_wrong: assert property (@(posedge clk) en |=> q != reference_q);
endmodule
""")
    args = ("prove", project, "--engine", "bmc", "--property")
    for name in ("p_comb", "p_seq"):
        assert claim(*args, name, "--frames", "3", cwd=cwd, code=1)["status"] == "BOUNDED_PASS"
    bundle = cwd / "procedural-witness"
    assert claim(*args, "p_wrong", "--frames", "3", "--bundle-dir", bundle,
                 cwd=cwd)["status"] == "BOUNDED_FAIL"
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", bundle, "--require-source-model", cwd=cwd)
    mutant = cwd / "procedural-mutation"
    mutant.mkdir()
    rtl = project.with_suffix(".sv").read_text(encoding="utf-8")
    changed = rtl.replace("y[2] = y[1];", "y[2] = y[1]; y[3] = ~a[0];")
    assert changed != rtl
    modified = project_from(mutant, "procedural_for", changed)
    bundle = mutant / "witness"
    result = claim("prove", modified, "--engine", "bmc", "--property", "p_comb",
                   "--frames", "3", "--bundle-dir", bundle, cwd=mutant)
    assert result["status"] == "BOUNDED_FAIL"
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", bundle, "--require-source-model", cwd=mutant)



def reject_invalid_procedural_for(cwd):
    for name, body, diagnostic in (
        ("dynamic_bound", "y = 2'b0; for (int i=0; i<a; ++i) y[0] = a;",
         "requires constant loop control"),
        ("repeated_value", "y = 2'b0; for (int i=0; i<2; i=i) y[i] = a;",
         "repeats a loop value"),
        ("incomplete_coverage", "for (int i=0; i<1; ++i) y[i] = a;",
         "not assigned on every control path"),
        ("invalid_index", "y = 2'b0; for (int i=0; i<3; ++i) y[i] = a;",
         "outside the declared packed range"),
        ("mutated_loop_counter", "int i; y = 2'b0; for (i=0; i<2; ++i) i = i+1;",
         "loop body cannot write the active counter"),
        ("unsigned_reused_counter", "int unsigned i; y = 2'b0; for (i=0; i<2; ++i) y[i] = a;",
         "requires a block-local signed 32-bit counter"),
    ):
        project = project_from(cwd, name, f"""
module {name}(input logic clk, a, output logic [1:0] y);
    always_comb begin {body} end
    p_check: assert property (@(posedge clk) y[0] == a);
endmodule
""")
        result = subprocess.run(
            [SOURCE, "prove", project, "--engine", "bmc", "--property", "p_check", "--frames", "2"],
            cwd=cwd, capture_output=True, encoding="utf-8", timeout=60)
        assert result.returncode == 2 and diagnostic in result.stderr, result.stderr
        assert ".sv:" in result.stderr


def reused_procedural_counters(cwd):
    project = project_from(cwd, "block_counters", """
module block_counters(input logic clk, en, input logic [3:0] a,
    output logic [3:0] red, q, output logic [2:0] after_loop, after_empty);
    logic [3:0] reference_q;
    always_comb begin
        int i;
        red = '0;
        for (i = 1; i < 4; i += 2) red[i] = a[i];
        after_loop = i[2:0];
        for (i = 3; i < 0; ++i) red[i] = 1'b1;
        after_empty = i[2:0];
    end
    always_ff @(posedge clk) begin
        integer k;
        logic [3:0] temporary;
        temporary = '0;
        for (k = 3; k >= 0; k -= 2) temporary[k] = a[k];
        if (en) q <= temporary | {3'b0, k[0]};
    end
    always_ff @(posedge clk) if (en) reference_q <= {a[3], 1'b0, a[1], 1'b1};
    p_loop: assert property (@(posedge clk) red == {a[3], 1'b0, a[1], 1'b0}
        && after_loop == 3'd5 && after_empty == 3'd3);
    p_sequential: assert property (@(posedge clk) q == reference_q |=> q == reference_q);
    p_mutation: assert property (@(posedge clk) after_empty == 3'd0);
endmodule
""")
    args = ("prove", project, "--engine", "bmc", "--property")
    for name in ("p_loop", "p_sequential"):
        assert claim(*args, name, "--frames", "3", cwd=cwd, code=1)["status"] == "BOUNDED_PASS"
    bundle = cwd / "loop-counter-witness"
    assert claim(*args, "p_mutation", "--frames", "3", "--bundle-dir", bundle,
                 cwd=cwd)["status"] == "BOUNDED_FAIL"
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", bundle, "--require-source-model", cwd=cwd)


def unsigned_procedural_counters(cwd):
    root = cwd / "unsigned-procedural-counters"
    root.mkdir()
    rtl = """
module unsigned_counters(input logic clk, en, input logic [31:0] a,
                         output logic [31:0] reversed, after_wrap, after_subtract, after_compound);
    logic [3:0] q, reference_q;
    logic seen_high, empty_loop;
    always_comb begin
        int unsigned count;
        for (int unsigned i = 0; i < 32; i++) begin
            reversed[i] = a[31-i];
        end
        seen_high = 1'b0;
        for (count = 33'h1ffffffff; count != 0; ++count) begin
            seen_high = count > 32'd2147483647 && count[31];
        end
        after_wrap = count;
        for (count = 0; count == 0; count -= 1) begin end
        after_subtract = count;
        for (count = 0; count == 0; count += ($signed(4'b1000) >>> 1)) begin end
        after_compound = count;
        empty_loop = 1'b1;
        for (int unsigned i = -1; i < 0; ++i) empty_loop = 1'b0;
    end
    always_ff @(posedge clk) if (en) begin
        for (int unsigned i = 0; i < 4; ++i) q[i] <= a[3-i];
    end
    always_ff @(posedge clk) if (en) reference_q <= {a[0], a[1], a[2], a[3]};
    p_comb: assert property (@(posedge clk)
        reversed == {a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7],
                     a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15],
                     a[16], a[17], a[18], a[19], a[20], a[21], a[22], a[23],
                     a[24], a[25], a[26], a[27], a[28], a[29], a[30], a[31]} &&
        after_wrap == 0 && after_subtract == 32'hffffffff &&
        after_compound == 32'd4 && seen_high && empty_loop);
    p_seq: assert property (@(posedge clk) en |=> q == reference_q);
    c_distinct: cover property (@(posedge clk) en && a[3:0] == 4'b0011 |=> q == 4'b1100);
endmodule
"""
    project = project_from(root, "unsigned_counters", rtl)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    for prop in ("p_comb", "p_seq"):
        proof = root / prop
        assert claim("dev-prove-events", project, "--property", prop, "--output-dir", proof,
                     cwd=root)["status"] == "PROVEN"
        assert claim("dev-verify-event-proof", project, "--property", prop, "--evidence-dir", proof,
                     cwd=root)["status"] == "PROOF_REVALIDATED"
    cover = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_distinct", "--output-dir", cover,
                 "--frames", "3", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_distinct", "--evidence-dir", cover,
                 cwd=root)["status"] == "REVALIDATED"

    source = root / "unsigned_counters.sv"
    source.write_text(rtl.replace("count -= 1", "count -= 0"), encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_comb",
                               "--output-dir", root / "rejected"], cwd=root,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "repeats a loop value" in rejected.stderr, rejected.stderr
    source.write_text(rtl, encoding="utf-8")

    four = root / "four.q3a"
    (root / "unsigned_four.sv").write_text(rtl.replace("q == reference_q", "q === reference_q"), encoding="utf-8")
    four.write_text(project.read_text(encoding="utf-8").replace(
        "Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT", "Q3A-FOUR-STATE-DEVELOPMENT").replace(
        "unsigned_counters.sv", "unsigned_four.sv"), encoding="utf-8")
    args = (four, "--property", "p_seq", "--evidence-dir", root / "four-proof", "--steps", "1")
    four_proof = claim("dev-prove-four-state", *args, cwd=root)
    assert four_proof["status"] == "BOUNDED_PASS", four_proof
    assert claim("dev-verify-four-state", *args, cwd=root)["status"] == "REVALIDATED"


def procedural_compound_assignments(cwd):
    root = cwd / "procedural-compound"
    root.mkdir()
    rtl = """
module compound_demo(input logic clk, d, input logic [3:0] a, b, index,
    output logic [7:0] y, output logic [3:0] stepped, local_partial, output logic [7:0] mixed_shift);
    logic [7:0] base, expected;
    logic [3:0] sampled, regular;
    always_comb begin
        logic [3:0] small;
        logic [3:0] partial;
        small = a;
        small += 4'd2;
        small -= 4'd1;
        stepped = small;
        y = {small, b};
        y |= 8'h04;
        y &= 8'hf7;
        y ^= 8'h70;
        y[3:0] += 4'd3;
        y[index] ^= d;
        mixed_shift = 8'd0;
        mixed_shift += ($signed(4'b1000) >>> 1);
        partial[1:0] = a[1:0];
        partial[1:0] ^= 2'b01;
        partial[3:2] = b[3:2];
        local_partial = partial;
    end
    assign base = ({a + 4'd1, b} | 8'h04) & 8'hf7 ^ 8'h70;
    always_comb begin
        expected = {base[7:4], base[3:0] + 4'd3};
        case (index)
            4'd0: expected[0] = expected[0] ^ d;
            4'd1: expected[1] = expected[1] ^ d;
            4'd2: expected[2] = expected[2] ^ d;
            4'd3: expected[3] = expected[3] ^ d;
            4'd4: expected[4] = expected[4] ^ d;
            4'd5: expected[5] = expected[5] ^ d;
            4'd6: expected[6] = expected[6] ^ d;
            4'd7: expected[7] = expected[7] ^ d;
            default: begin end
        endcase
    end
    always_ff @(posedge clk) begin
        logic [3:0] next;
        next = stepped;
        next ^= b;
        sampled <= next;
    end
    always_ff @(posedge clk) regular <= (a + 4'd1) ^ b;
    p_comb: assert property (@(posedge clk) y == expected && stepped == a+4'd1 &&
        mixed_shift == 8'd4 && local_partial == {b[3:2], a[1:0] ^ 2'b01});
    p_next: assert property (@(posedge clk) 1'b1 |=> sampled == regular);
    c_written: cover property (@(posedge clk) d && a == 4'h0 && b == 4'h0 && index == 4'd6 && y == 8'h27);
endmodule
"""
    project = project_from(root, "compound_demo", rtl)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    for prop in ("p_comb", "p_next"):
        output = root / prop
        result = claim("dev-prove-events", project, "--property", prop, "--output-dir", output, cwd=root)
        assert result["status"] == "PROVEN", result
        assert claim("dev-verify-event-proof", project, "--property", prop, "--evidence-dir", output,
                     cwd=root)["status"] == "PROOF_REVALIDATED"
    cover = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_written", "--output-dir", cover,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_written",
                 "--evidence-dir", cover, cwd=root)["status"] == "REVALIDATED"
    source = project.with_suffix(".sv")
    source.write_text(rtl.replace("small = a;", ""), encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_comb",
                               "--output-dir", root / "rejected"], cwd=root,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "read before the selected bits are assigned" in rejected.stderr, rejected.stderr

    four = project_from(root, "compound_four", """
module compound_four(input logic clk, input logic [3:0] a);
    logic [3:0] q;
    logic sampled;
    always_comb begin
        q = a;
        q |= 4'b0100;
        q ^= 4'b0010;
    end
    always_ff @(posedge clk) sampled <= q[0];
    p_xz: assert property (@(posedge clk) q === ((a | 4'b0100) ^ 4'b0010));
    c_xz: cover property (@(posedge clk) a === 4'bzx00 && q === 4'bx110);
endmodule
""")
    with four.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    args = (four, "--property", "p_xz", "--evidence-dir", root / "four-proof", "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=root)["status"] == "BOUNDED_PASS"
    assert claim("dev-verify-four-state", *args, cwd=root)["status"] == "REVALIDATED"
    args = (four, "--property", "c_xz", "--evidence-dir", root / "four-cover", "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=root)["status"] == "COVERED"
    replay = claim("dev-verify-four-state", *args, cwd=root)
    assert replay["status"] == "COVERED" and replay["source_replayed"], replay


def procedural_array_patterns(cwd):
    root = cwd / "procedural-array-patterns"
    root.mkdir()
    rtl = """
module runtime_patterns(input logic clk, choose, input logic [3:0] a, b,
    output logic [3:0] ascending[0:1], descending[3:2], driven[2],
    output logic [1:0] flags, output logic [7:0] widened);
    typedef enum logic [1:0] {OFF=2'b01, ON=2'b10} mode_t;
    mode_t modes[2];
    logic signed [7:0] negatives[2];
    logic [3:0] defaults[2];
    logic [7:0] snapshot;
    logic sampled;
    always_comb begin
        ascending = '{a, b};
        ascending = '{ascending[1], ascending[0]};
        if (choose) ascending[0] ^= 4'h8;
        descending = '{a, b};
        negatives = '{default: -4'sd3};
        modes = '{default: choose ? ON : OFF};
        defaults = '{default: '1};
        snapshot = {defaults[0], defaults[1]};
        defaults = '{default: choose ? a : b};
        defaults[1] = defaults[0] + 4'd1;
    end
    if (1) begin : pattern_driver
        assign driven = '{default: choose ? a : b};
        assign flags = '{a[0], b[0]};
    end
    assign widened = negatives[1];
    always_ff @(posedge clk) sampled <= ascending[0][0];
    p_values: assert property (@(posedge clk)
        ascending[0] == (choose ? b ^ 4'h8 : b) && ascending[1] == a &&
        descending[3] == a && descending[2] == b && widened == 8'hfd &&
        snapshot == 8'hff && modes[0] == modes[1] && modes[0] == (choose ? ON : OFF) &&
        defaults[0] == (choose ? a : b) && defaults[1] == (choose ? a : b) + 4'd1 &&
        driven[0] == (choose ? a : b) && driven[1] == driven[0] && flags == {a[0], b[0]});
    c_distinct: cover property (@(posedge clk)
        choose && a == 4'h3 && b == 4'h5 && ascending[0] == 4'hd && descending[2] == 4'h5);
endmodule
"""
    project = project_from(root, "runtime_patterns", rtl)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    proof = root / "proof"
    result = claim("dev-prove-events", project, "--property", "p_values", "--output-dir", proof, cwd=root)
    assert result["status"] == "PROVEN", result
    assert claim("dev-verify-event-proof", project, "--property", "p_values", "--evidence-dir", proof,
                 cwd=root)["status"] == "PROOF_REVALIDATED"
    cover = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_distinct", "--output-dir", cover,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_distinct", "--evidence-dir", cover,
                 cwd=root)["status"] == "REVALIDATED"
    source = project.with_suffix(".sv")
    for old, new, diagnostic in (
        ("descending = '{a, b};", "descending = '{a};", "requires one positional value per element"),
        ("ascending = '{a, b};", "ascending[0] = '{default: a};", "requires a whole packed vector or fixed unpacked array"),
        ("assign flags = '{a[0], b[0]};", "assign flags[0] = '{default: a[0]};",
         "requires a whole packed vector or fixed unpacked array"),
        ("choose ? ON : OFF", "2'b00", "array pattern element requires a value of the same enum type"),
    ):
        source.write_text(rtl.replace(old, new), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_values",
                                   "--output-dir", root / "rejected"], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def whole_unpacked_array_assignments(cwd):
    root = cwd / "whole-unpacked-array"
    root.mkdir()
    rtl = """
module array_copies(input logic clk, swap, input logic [4:0] source[3:2],
    output logic [4:0] wired[0:1], staged[1:0], constants_out[0:1]);
    typedef enum logic [1:0] {MODE_A=2'b01, MODE_B=2'b10} mode_t;
    typedef enum logic [1:0] {OTHER=2'b01} other_t;
    localparam logic [4:0] PRESET[2] = '{5'd17, 5'd23};
    mode_t modes[2], moved[2];
    other_t foreign[2];
    logic sampled;
    assign modes = '{MODE_A, MODE_B};
    assign foreign = '{default: OTHER};
    assign moved = modes;
    if (1) begin : forward
        assign wired = (source);
    end
    always_comb begin
        staged = wired;
        if (swap) staged[1] = wired[1];
        constants_out = PRESET;
    end
    always_ff @(posedge clk) sampled <= staged[1][0];
    p_order: assert property (@(posedge clk)
        wired[0] == source[3] && wired[1] == source[2] &&
        staged[1] == (swap ? source[2] : source[3]) && staged[0] == source[2] &&
        constants_out[0] == 5'd17 && constants_out[1] == 5'd23 &&
        moved[0] == MODE_A && moved[1] == MODE_B);
    c_copy: cover property (@(posedge clk)
        !swap && source[3] == 5'd11 && source[2] == 5'd13 && staged[1] == 5'd11 && staged[0] == 5'd13);
endmodule
"""
    project = project_from(root, "array_copies", rtl)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    proof = root / "proof"
    result = claim("dev-prove-events", project, "--property", "p_order", "--output-dir", proof, cwd=root)
    assert result["status"] == "PROVEN", result
    assert claim("dev-verify-event-proof", project, "--property", "p_order", "--evidence-dir", proof,
                 cwd=root)["status"] == "PROOF_REVALIDATED"
    cover = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_copy", "--output-dir", cover,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_copy", "--evidence-dir", cover,
                 cwd=root)["status"] == "REVALIDATED"
    for old, new, diagnostic in (
        ("assign moved = modes;", "assign moved = foreign;", "requires a layout-compatible array"),
        ("assign wired = (source);", "assign wired = 10'b0;", "requires a layout-compatible array"),
        ("staged = wired;", "staged |= wired;", "compound assignment requires an unpacked array element"),
    ):
        project.with_suffix(".sv").write_text(rtl.replace(old, new), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_order",
                                   "--output-dir", root / "rejected"], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def legacy_always_and_case_qualifiers(cwd):
    project = project_from(cwd, "legacy_always", """
module legacy_always(input logic clk, input logic [1:0] a,
    output logic y, z, q, reference_q);
    always @* begin
        unique casez (a)
            2'b0?: y = 1'b1;
            2'b?0: y = 1'b0;
            default: y = 1'b0;
        endcase
    end
    always @(*) z = a[0];
    always @(posedge clk) q <= z;
    always_ff @(posedge clk) reference_q <= a[0];
    p_comb: assert property (@(posedge clk) y == !a[1] && z == a[0]);
    p_seq: assert property (@(posedge clk) 1'b1 |=> q == reference_q);
    p_overlap: assert property (@(posedge clk) (a == 2'b00) |-> !y);
endmodule
""")
    args = ("prove", project, "--engine", "bmc", "--property")
    for name in ("p_comb", "p_seq"):
        assert claim(*args, name, "--frames", "3", cwd=cwd, code=1)["status"] == "BOUNDED_PASS"
    bundle = cwd / "case-overlap-witness"
    assert claim(*args, "p_overlap", "--frames", "3", "--bundle-dir", bundle,
                 cwd=cwd)["status"] == "BOUNDED_FAIL"
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", bundle, "--require-source-model", cwd=cwd)

    rejected = project_from(cwd, "no_sensitivity", """
module no_sensitivity(input logic clk, output logic y);
    always @(*) y = 1'b1;
    p_check: assert property (@(posedge clk) y);
endmodule
""")
    result = subprocess.run(
        [SOURCE, "prove", rejected, "--engine", "bmc", "--property", "p_check", "--frames", "2"],
        cwd=cwd, capture_output=True, encoding="utf-8", timeout=60)
    assert result.returncode == 2 and "wildcard always requires a sensitivity dependency" in result.stderr


def procedural_locals(cwd):
    project = project_from(cwd, "procedural_locals", """
module procedural_locals(input logic clk, en, input logic [3:0] a,
    output logic [3:0] y, q, q_later);
    typedef logic [3:0] word_t;
    logic [3:0] reference_y, reference_q;
    always_comb begin
        word_t temp;
        if (en) begin
            logic [3:0] inner;
            inner = ~a;
            temp = inner;
        end else begin
            temp = a;
        end
        y = temp;
        temp = '0;
    end
    assign reference_y = en ? ~a : a;
    always_ff @(posedge clk) begin
        logic [3:0] temp;
        temp = y;
        q <= temp;
        case (a[0])
            1'b0: temp = a;
            default: temp = ~a;
        endcase
        q_later <= temp;
    end
    always_ff @(posedge clk) begin
        reference_q <= reference_y;
    end
    logic [3:0] reference_later;
    always_ff @(posedge clk) begin
        reference_later <= a[0] ? ~a : a;
    end
    p_comb: assert property (@(posedge clk) y == reference_y);
    p_seq: assert property (@(posedge clk) 1'b1 |=> q == reference_q && q_later == reference_later);
    p_false: assert property (@(posedge clk) 1'b1 |=> q_later != reference_later);
endmodule
""")
    args = ("prove", project, "--engine", "bmc", "--property")
    for name in ("p_comb", "p_seq"):
        result = claim(*args, name, "--frames", "3", cwd=cwd, code=1)
        assert result["status"] == "BOUNDED_PASS"
    bundle = cwd / "procedural-locals-witness"
    assert claim(*args, "p_false", "--frames", "3", "--bundle-dir", bundle,
                 cwd=cwd)["status"] == "BOUNDED_FAIL"
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", bundle, "--require-source-model", cwd=cwd)


def partially_assigned_local(cwd):
    project = project_from(cwd, "partially_assigned_local", """
module partially_assigned_local(input logic clk, a, output logic y);
    always_comb begin
        logic [1:0] tmp;
        tmp[0] = a;
        y = tmp[0];
    end
    p_check: assert property (@(posedge clk) y == a);
endmodule
""")
    assert claim("prove", project, "--engine", "bmc", "--property", "p_check",
                 "--frames", "2", cwd=cwd, code=1)["status"] == "BOUNDED_PASS"


def reject_invalid_procedural_local(cwd):
    for name, body, diagnostic in (
        ("uninitialized_local", "logic temp; if (en) temp = a; y = temp;",
         "is read before a complete assignment"),
        ("uninitialized_local_slice", "logic [1:0] tmp; tmp[0] = a; y = tmp[1];",
         "is read before the selected bits are assigned"),
        ("escaped_local", "begin logic temp; temp = a; end y = temp;",
         "unresolved expression name 'temp'"),
        ("shadowed_local", "logic a; a = 1'b0; y = a;",
         "duplicates or shadows a declared name 'a'"),
    ):
        project = project_from(cwd, name, f"""
module {name}(input logic clk, en, a, output logic y);
    always_comb begin {body} end
    p_check: assert property (@(posedge clk) y == a);
endmodule
""")
        result = subprocess.run(
            [SOURCE, "prove", project, "--engine", "bmc", "--property", "p_check", "--frames", "2"],
            cwd=cwd, capture_output=True, encoding="utf-8", timeout=60)
        assert result.returncode == 2 and diagnostic in result.stderr, result.stderr


def enum_state_machine(cwd):
    project = project_from(cwd, "enum_state_machine", """
module enum_state_machine(input logic clk, reset, en, output logic [1:0] q);
    typedef enum logic [1:0] {IDLE = 2'b00, BUSY = 2'b10, DONE} state_t;
    typedef state_t state_alias;
    state_alias state;
    logic [1:0] ref_state;
    assign q = state;
    always_ff @(posedge clk) begin
        if (reset) state <= IDLE;
        else unique case (state)
            IDLE: state <= (en) ? BUSY : IDLE;
            BUSY: state <= DONE;
            DONE: state <= IDLE;
            default: state <= IDLE;
        endcase
    end
    always_ff @(posedge clk) begin
        if (reset) ref_state <= 2'b00;
        else case (ref_state)
            2'b00: ref_state <= en ? 2'b10 : 2'b00;
            2'b10: ref_state <= 2'b11;
            default: ref_state <= 2'b00;
        endcase
    end
    p_step: assert property (@(posedge clk) q == ref_state |=> q == ref_state);
    p_recover: assert property (@(posedge clk) q == 2'b01 |=> q == IDLE);
    p_false: assert property (@(posedge clk) q == 2'b01 |=> q != IDLE);
    c_illegal: cover property (@(posedge clk) q == 2'b01);
endmodule
""")
    args = ("prove", project, "--engine", "bmc", "--property")
    for name in ("p_step", "p_recover"):
        assert claim(*args, name, "--frames", "3", cwd=cwd, code=1)["status"] == "BOUNDED_PASS"
    assert claim(*args, "c_illegal", "--frames", "3", cwd=cwd)["status"] == "COVERED"
    bundle = cwd / "enum-recovery-witness"
    assert claim(*args, "p_false", "--frames", "3", "--bundle-dir", bundle,
                 cwd=cwd)["status"] == "BOUNDED_FAIL"
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", bundle, "--require-source-model", cwd=cwd)


def signed_and_default_enum(cwd):
    project = project_from(cwd, "signed_enums", """
`define COUNT_STATES LOW, HIGH
module signed_enums(input logic clk, en, output logic y);
    typedef enum {`COUNT_STATES} int_t;
    typedef enum logic signed [1:0] {NEG=2'b11, ZERO} small_t;
    int_t flag;
    small_t value;
    assign flag = en ? HIGH : LOW;
    assign value = en ? NEG : ZERO;
    assign y = (value < 0) && flag == 32'sd1;
    p_valid: assert property (@(posedge clk) y == en);
endmodule
""")
    assert claim("prove", project, "--engine", "bmc", "--property", "p_valid",
                 "--frames", "2", cwd=cwd, code=1)["status"] == "BOUNDED_PASS"


def reject_invalid_enum(cwd):
    for name, declarations, assignment, diagnostic in (
        ("enum_duplicate_value", "typedef enum logic [1:0] {A=2'b01, B=2'b01} t; t s;",
         "s <= A;", "duplicates another encoding in the same enum"),
        ("enum_increment_overflow", "typedef enum logic [1:0] {A=2'b11, B} t; t s;",
         "s <= A;", "overflows its enum base type"),
        ("enum_wrong_literal_width", "typedef enum logic [1:0] {A=3'b001} t; t s;",
         "s <= A;", "sized literal with a width different"),
        ("enum_implicit_integer_assignment", "typedef enum logic [1:0] {A=2'b01} t; t s;",
         "s <= 2'b01;", "enum assignment requires a value of the same enum type"),
        ("enum_cross_type", "typedef enum logic {A} t; typedef enum logic {B} u; t s;",
         "s <= B;", "enum assignment requires a value of the same enum type"),
    ):
        project = project_from(cwd, name, f"""
module {name}(input logic clk, output logic y);
    {declarations}
    assign y = (s == A);
    always_ff @(posedge clk) begin {assignment} end
    p_check: assert property (@(posedge clk) y);
endmodule
""")
        result = subprocess.run(
            [SOURCE, "prove", project, "--engine", "bmc", "--property", "p_check", "--frames", "2"],
            cwd=cwd, capture_output=True, encoding="utf-8", timeout=60)
        assert result.returncode == 2 and diagnostic in result.stderr, result.stderr
        assert ".sv:" in result.stderr


def package_packed_types(cwd):
    workspace = cwd / "package-project"
    workspace.mkdir()
    project = project_from(workspace, "package_top", """
module package_top import rtl_types::index_t; (
    input logic clk, input rtl_types::word_t data, input index_t choose,
    output logic y, output rtl_types::packet_t packet);
    import rtl_types::*;
    word_t temp;
    assign temp = data;
    assign packet.value = temp;
    assign packet.enabled = choose;
    assign y = (packet.value < 0) && packet.enabled;
    p_same: assert property (@(posedge clk) y == (data[3] && choose) && packet == {data, choose});
    p_false: assert property (@(posedge clk) y != (data[3] && choose));
endmodule
""")
    (workspace / "types.sv").write_text("""
package rtl_types;
    typedef logic signed [3:0] signed_base_t;
    typedef signed_base_t word_t;
    typedef bit index_t;
    typedef struct packed { word_t value; index_t enabled; } packet_t;
endpackage : rtl_types
""", encoding="utf-8")
    module_source = 'source systemverilog "package_top.sv"'
    listed = project.read_text(encoding="utf-8")
    assert module_source in listed
    project.write_text(listed.replace(module_source, 'source systemverilog "types.sv"\n' + module_source),
                       encoding="utf-8")
    args = ("prove", project, "--engine", "bmc", "--property")
    assert claim(*args, "p_same", "--frames", "2", cwd=workspace, code=1)["status"] == "BOUNDED_PASS"
    bundle = workspace / "package-witness"
    assert claim(*args, "p_false", "--frames", "2", "--bundle-dir", bundle,
                 cwd=workspace)["status"] == "BOUNDED_FAIL"
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", bundle, "--require-source-model", cwd=workspace)

    project.write_text(listed + 'source systemverilog "types.sv"\n', encoding="utf-8")
    result = subprocess.run(
        [SOURCE, *args, "p_same", "--frames", "2"], cwd=workspace, capture_output=True,
        encoding="utf-8", timeout=60)
    assert result.returncode == 2 and "package parsed after its importer" in result.stderr, result.stderr


def packed_struct_fields(cwd):
    project = project_from(cwd, "packet_layout", """
typedef struct packed {
    logic signed [2:0] payload;
    logic [0:1] tag;
    logic valid;
} packet_t;
module packet_layout(input logic clk, en, input logic [5:0] a,
    output packet_t assembled, output logic neg, output logic [5:0] stored_bits);
    packet_t wired;
    packet_t stored;
    logic [5:0] reference_bits, reference_stored;
    always_comb begin
        assembled.payload = a[5:3];
        assembled.tag = a[2:1];
        assembled.valid = a[0];
        if (en) assembled.tag[1] = a[0];
    end
    assign wired.payload = assembled.payload;
    assign wired.tag = assembled.tag;
    assign wired.valid = assembled.valid;
    assign neg = wired.payload < 0;
    assign stored_bits = stored;
    assign reference_bits = en ? {a[5:2], a[0], a[0]} : a;
    always_ff @(posedge clk) begin
        if (en) begin
            stored.payload <= wired.payload;
            stored.valid <= wired.valid;
        end
    end
    always_ff @(posedge clk) begin
        if (en) reference_stored <= {a[5:3], reference_stored[2:1], a[0]};
    end
    p_fields: assert property (@(posedge clk) assembled == reference_bits && neg == a[5]);
    p_seq: assert property (@(posedge clk) stored_bits == reference_stored |=> stored_bits == reference_stored);
    p_false: assert property (@(posedge clk) en && a[0] |-> !assembled.tag[1]);
endmodule
""")
    args = ("prove", project, "--engine", "bmc", "--property")
    for name in ("p_fields", "p_seq"):
        assert claim(*args, name, "--frames", "3", cwd=cwd, code=1)["status"] == "BOUNDED_PASS"
    bundle = cwd / "struct-witness"
    assert claim(*args, "p_false", "--frames", "3", "--bundle-dir", bundle,
                 cwd=cwd)["status"] == "BOUNDED_FAIL"
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", bundle, "--require-source-model", cwd=cwd)


def reject_invalid_packed_struct(cwd):
    for name, declarations, assignment, diagnostic in (
        ("unknown_struct_field", "typedef struct packed { logic v; } t; t d;",
         "assign d.v = a; assign y = d.missing;", "unknown packed struct field 'missing'"),
        ("duplicate_struct_field", "typedef struct packed { logic v, v; } t; t d;",
         "assign d.v = a; assign y = d.v;", "duplicate packed struct field 'v'"),
        ("too_wide_struct", "typedef struct packed { logic [8191:0] v; logic last; } t; t d;",
         "assign d = '0; assign y = d.last;", "packed struct width exceeds the packed profile limit"),
    ):
        project = project_from(cwd, name, f"""
module {name}(input logic clk, a, output logic y);
    {declarations}
    {assignment}
    p_check: assert property (@(posedge clk) y == a);
endmodule
""")
        result = subprocess.run(
            [SOURCE, "prove", project, "--engine", "bmc", "--property", "p_check", "--frames", "2"],
            cwd=cwd, capture_output=True, encoding="utf-8", timeout=60)
        assert result.returncode == 2 and diagnostic in result.stderr, result.stderr


def automatic_functions(cwd):
    project = project_from(cwd, "function_calls", """
module function_child(input logic [2:0] a, output logic [2:0] b);
    function automatic logic [2:0] step(input logic [2:0] value);
        return value + 3'd2;
    endfunction
    assign b = step(a);
endmodule

module function_calls(input logic clk, en, input logic [2:0] a, b,
    output logic [7:0] wide, output logic negative, chosen, sign_tmp,
    output logic [2:0] q, scrambled);
    localparam integer W = 3;
    localparam logic [2:0] OFFSET = 3'd1;
    logic [2:0] narrow_reference, choice_reference, child_bits, q_reference;
    function automatic logic [W-1:0] step(input logic [W-1:0] value);
        return value + OFFSET;
    endfunction : step
    function automatic logic signed [4:0] widen(input logic signed [2:0] value);
        begin
            widen = value;
        end
    endfunction
    function automatic logic [2:0] twice(input logic [2:0] value);
        return step(step(value));
    endfunction
    function automatic logic hi(input logic [0:2] value);
        return value[0];
    endfunction
    function automatic logic [2:0] all_bits();
        return '1;
    endfunction
    function automatic logic [2:0] scramble(input logic [2:0] data, input logic invert);
        logic [2:0] tmp;
        for (int i = 0; i < 3; i++) tmp[i] = data[i] ^ invert;
        if (invert) return tmp; else return step(tmp);
    endfunction
    function automatic logic [2:0] early(input logic [2:0] data, input logic gate);
        logic [2:0] tmp;
        if (gate) return 3'd7;
        else tmp = data;
        case (tmp)
            3'd0: return 3'd5;
            3'd1: tmp = 3'd3;
            default: tmp = data;
        endcase
        for (int i = 0; i < 3; i++) begin
            if (tmp[i]) return 3'd1 + i;
        end
        early = 3'd0;
    endfunction
    function automatic logic signed_local(input logic [2:0] data);
        logic signed [2:0] tmp;
        tmp = data;
        return tmp < 0;
    endfunction
    assign wide = step(a) + {5'b0, (all_bits() & 3'b001)};
    assign negative = widen(a) < 0;
    assign sign_tmp = signed_local(a);
    assign scrambled = scramble(a, en);
    assign narrow_reference = a + 3'd1;
    assign choice_reference = (en ? b : a) + 3'd2;
    always_comb begin
        if (en) chosen = 1'b1; else chosen = 1'b0;
        case (hi(twice(en ? b : a)))
            1'b1: chosen = chosen ^ 1'b1;
            default: chosen = chosen ^ 1'b0;
        endcase
    end
    always_ff @(posedge clk) if (en) q <= step(b);
    always_ff @(posedge clk) if (en) q_reference <= b + 3'd1;
    function_child u_child(.a(a), .b(child_bits));
    p_values: assert property (@(posedge clk) wide == ({5'b0, narrow_reference} + 8'd1)
        && negative == a[2] && chosen == (en ^ choice_reference[2])
        && child_bits == (a + 3'd2) && sign_tmp == a[2]
        && scrambled == (en ? ~a : narrow_reference)
        && hi(a) == a[2] && all_bits() == 3'b111
        && early(a, en) == (en ? 3'd7 : a == 3'd0 ? 3'd5 :
            a[0] ? 3'd1 : a[1] ? 3'd2 : a[2] ? 3'd3 : 3'd0));
    p_sequential: assert property (@(posedge clk) q == q_reference |=> q == q_reference);
    p_mutation: assert property (@(posedge clk) a == 3'd7 |-> wide == 8'd9);
    p_early_mutation: assert property (@(posedge clk) !en && a == 3'd4 |-> early(a, en) == 3'd4);
endmodule
""")
    args = ("prove", project, "--engine", "bmc", "--property")
    for name in ("p_values", "p_sequential"):
        assert claim(*args, name, "--frames", "3", cwd=cwd, code=1)["status"] == "BOUNDED_PASS"
    for name in ("p_mutation", "p_early_mutation"):
        bundle = cwd / f"function-witness-{name}"
        assert claim(*args, name, "--frames", "3", "--bundle-dir", bundle,
                     cwd=cwd)["status"] == "BOUNDED_FAIL"
        assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
            "--verify-bundle", bundle, "--require-source-model", cwd=cwd)


def reject_unsupported_functions(cwd):
    for name, declaration, call, diagnostic in (
        ("recursive_function", "function automatic logic f(input logic b); return f(b); endfunction",
         "f(a)", "recursive or excessively nested function call 'f'"),
        ("implicit_function_dependency", "function automatic logic f(); return a; endfunction",
         "f()", "unresolved expression name 'a'"),
        ("wrong_function_arity", "function automatic logic f(input logic b); return b; endfunction",
         "f(a, a)", "incorrect input argument count"),
        ("static_function", "function logic f(input logic b); return b; endfunction",
         "f(a)", "function subset requires automatic lifetime"),
        ("function_with_outputs", "function automatic logic f(output logic b); return b; endfunction",
         "f(a)", "pure functions require input-only arguments"),
        ("incomplete_function", "function automatic logic f(input logic b); if (b) return b; endfunction",
         "f(a)", "has a path without a complete result"),
        ("function_reads_local_early",
         "function automatic logic f(input logic b); logic tmp; if (b) tmp = b; return tmp; endfunction",
         "f(a)", "read before a complete assignment"),
    ):
        project = project_from(cwd, name, f"""
module {name}(input logic clk, a, output logic y);
    {declaration}
    assign y = {call};
    p_check: assert property (@(posedge clk) y);
endmodule
""")
        result = subprocess.run(
            [SOURCE, "prove", project, "--engine", "bmc", "--property", "p_check", "--frames", "2"],
            cwd=cwd, capture_output=True, encoding="utf-8", timeout=60)
        assert result.returncode == 2 and diagnostic in result.stderr, result.stderr
        assert ".sv:" in result.stderr, result.stderr


def automatic_tasks(cwd):
    project = project_from(cwd, "copyout_tasks", """
`timescale 1ns/1ps
module copyout_tasks(input logic clk, en, input logic [3:0] data, input logic [1:0] seed,
    output logic [3:0] y, q, output logic changed,
    output logic [5:0] extended, output logic [2:0] tap,
    output logic [1:0] first_set, updated_seed, sampled_index);
    function automatic logic [1:0] add_pair(input logic [1:0] a, b);
        return a + b;
    endfunction
    task automatic mix(input logic [3:0] d, output logic [1:0] low, inout logic [1:0] high);
        low = add_pair(d[1:0], high);
        high = d[3:2] ^ high;
    endtask : mix
    task automatic packet(input logic [3:0] d, input logic [1:0] initial_high, output logic [3:0] packed_value);
        packed_value[3:2] = initial_high;
        mix(d, packed_value[1:0], packed_value[3:2]);
    endtask
    task automatic sample(input logic signed [2:0] input_bits,
        output logic signed [2:0] saved_bits, inout logic [2:0] current_bits);
        saved_bits = input_bits;
        current_bits = current_bits ^ 3'b111;
    endtask
    task automatic locate(input logic [3:0] d, input logic stop,
        output logic [1:0] index, inout logic [1:0] state);
        if (stop) begin
            index = 2'd3;
            return;
        end
        case (d)
            4'b0000: begin
                index = 2'd0;
                state = 2'd0;
                return;
            end
            default: state = state + 2'd1;
        endcase
        for (int i = 0; i < 4; i++) begin
            if (d[i]) begin
                index = i;
                return;
            end
        end
        index = 2'd2;
        state = state ^ 2'd3;
    endtask
    logic [1:0] ref_low, ref_high, ref_index, clocked_ref;
    assign ref_index = en ? 2'd3 : data[0] ? 2'd0 : data[1] ? 2'd1 : data[2] ? 2'd2 :
        data[3] ? 2'd3 : 2'd0;
    always_comb begin
        updated_seed = seed;
        locate(data, en, first_set, updated_seed);
    end
    always_ff @(posedge clk) begin
        logic [1:0] index, state;
        state = seed;
        locate(data, en, index, state);
        sampled_index <= index;
    end
    always_ff @(posedge clk) clocked_ref <= ref_index;
    logic [3:0] ref_q;
    assign ref_low = data[1:0] + seed;
    assign ref_high = data[3:2] ^ seed;
    always_comb begin
        packet(data, seed, y);
        changed = y[3:2] != seed;
    end
    always_ff @(posedge clk) begin
        logic [3:0] temporary;
        packet(data, seed, temporary);
        if (en) q <= temporary;
    end
    always_ff @(posedge clk) if (en) ref_q <= {ref_high, ref_low};
    always_comb begin
        tap = data[2:0];
        sample(tap, extended, tap);
    end
    p_copyout: assert property (@(posedge clk) y == {ref_high, ref_low} && changed == (ref_high != seed)
        && extended == {data[2], data[2], data[2], data[2:0]} && tap == ~data[2:0]
        && first_set == ref_index && updated_seed == (en ? seed : data == 4'b0 ? 2'b0 : seed + 2'd1));
    p_clocked: assert property (@(posedge clk) q == ref_q |=> q == ref_q && sampled_index == clocked_ref);
    p_mutation: assert property (@(posedge clk) y[3:2] == seed);
    p_early_mutation: assert property (@(posedge clk)
        !en && data == 4'b1010 |-> first_set == 2'd3);
endmodule
""")
    args = ("prove", project, "--engine", "bmc", "--property")
    for name in ("p_copyout", "p_clocked"):
        assert claim(*args, name, "--frames", "3", cwd=cwd, code=1)["status"] == "BOUNDED_PASS"
    for name in ("p_mutation", "p_early_mutation"):
        bundle = cwd / f"task-witness-{name}"
        assert claim(*args, name, "--frames", "3", "--bundle-dir", bundle,
                     cwd=cwd)["status"] == "BOUNDED_FAIL"
        assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
            "--verify-bundle", bundle, "--require-source-model", cwd=cwd)




def concatenated_procedural_destinations(cwd):
    root = cwd / "concatenated-destinations"
    root.mkdir()
    profile = "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
    source = """
module concat_model(input logic clk, rst_n, override_value,
    input logic [3:0] a, b, input logic signed [2:0] signed_word);
    logic [3:0] left, right, q_hi, q_lo, reordered;
    logic [3:0] ref_hi, ref_lo, ref_order;
    logic [1:0] signed_hi;
    logic [2:0] signed_lo;
    always_comb begin
        left = a;
        right = b;
        {left, {right}} = {right, left};
        {signed_hi, signed_lo} = signed_word;
    end
    always_ff @(posedge clk) begin
        logic [3:0] tmp_h, tmp_l;
        {tmp_h, tmp_l} = {left, right};
        if (!rst_n) begin
            {q_hi, q_lo, reordered} <= '0;
        end else begin
            {q_hi, q_lo} <= {tmp_h, tmp_l};
            {reordered[1:0], reordered[3:2]} <= a;
            if (override_value) q_lo <= 4'hf;
        end
    end
    always_ff @(posedge clk) begin
        ref_hi <= rst_n ? b : 4'd0;
        ref_lo <= rst_n ? (override_value ? 4'hf : a) : 4'd0;
        ref_order <= rst_n ? {a[1:0], a[3:2]} : 4'd0;
    end
    p_comb: assert property (@(posedge clk) left == b && right == a &&
        {signed_hi, signed_lo} == {{2{signed_word[2]}}, signed_word});
    p_clock: assert property (@(posedge clk) 1'b1 |=> {q_hi, q_lo, reordered} == {ref_hi, ref_lo, ref_order});
    c_swap: cover property (@(posedge clk)
        !rst_n ##1 rst_n && !override_value && a == 4'h3 && b == 4'h8 ##1
        {q_hi, q_lo, reordered} == 12'h83c);
endmodule
"""
    project = project_from(root, "concat_model", source)
    with project.open("a", encoding="utf-8") as options:
        options.write(profile + "option event_cnf compact-v3\n")
    for prop in ("p_comb", "p_clock"):
        evidence = root / prop
        result = claim("dev-prove-events", project, "--property", prop,
                       "--output-dir", evidence, cwd=root)
        assert result["status"] == "PROVEN"
        checked = claim("dev-verify-event-proof", project, "--property", prop,
                        "--evidence-dir", evidence, cwd=root)
        assert checked["status"] == "PROOF_REVALIDATED"
        for kind in ("initiation", "consecution", "safety"):
            assert "Q3A_PROOF_CHECK ACCEPTED" in run(
                "--check-drat", evidence / f"{kind}.cnf", evidence / f"{kind}.q3adrat",
                "--model-sha256", checked["certificate_model_sha256"], "--query-kind", f"pdr-{kind}",
                cwd=root, executable=CHECKER)
    trace = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_swap", "--output-dir", trace,
                 "--frames", "5", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_swap", "--evidence-dir", trace,
                 cwd=root)["status"] == "REVALIDATED"

    path = project.with_suffix(".sv")
    for original, replacement, diagnostic in (
        ("{left, {right}}", "{left, {left}}", "overlapping slices in concatenated destination"),
        ("{reordered[1:0], reordered[3:2]}", "{reordered[1:0], reordered[1:0]}", "overlapping slices"),
        ("logic [3:0] left, right", "wire [3:0] left, right", "procedural assignment to wire"),
    ):
        path.write_text(source.replace(original, replacement), encoding="utf-8")
        result = subprocess.run([SOURCE, "dev-check-events", project, "--property", "c_swap",
                                 "--output-dir", root / "invalid", "--frames", "1"],
                                cwd=root, capture_output=True, encoding="utf-8", timeout=60)
        assert result.returncode == 2 and diagnostic in result.stderr, result.stderr


def task_module_effects(cwd):
    root = cwd / "task-module-effects"
    root.mkdir()
    profile = "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
    rtl = """
module task_effect(input logic clk, stop, input logic [7:0] data, seed,
    output logic [7:0] deliver, stage, q);
    logic [7:0] expected_stage, expected_result, expected_q;
    task automatic change_stage(input logic [3:0] low);
        stage[3:0] = low;
        if (stop) return;
        stage[7:4] = data[7:4];
    endtask
    task automatic calculate(input logic [7:0] snapshot, output logic [7:0] result);
        change_stage(snapshot[3:0] ^ data[3:0]);
        deliver[7:4] = 4'hf;
        result = stage + {4'd0, deliver[7:4]};
    endtask
    task automatic observe(output logic [7:0] result);
        result = deliver;
    endtask
    always_comb begin
        stage = seed;
        deliver = seed;
        calculate(deliver, deliver);
    end
    always_ff @(posedge clk) begin
        logic [7:0] temporary;
        observe(temporary);
        q <= temporary;
    end
    assign expected_stage = {stop ? seed[7:4] : data[7:4], seed[3:0] ^ data[3:0]};
    assign expected_result = expected_stage + 8'd15;
    always_ff @(posedge clk) expected_q <= expected_result;
    p_effect: assert property (@(posedge clk) stage == expected_stage && deliver == expected_result);
    p_sample: assert property (@(posedge clk) 1'b1 |=> q == expected_q);
    p_wrong: assert property (@(posedge clk) stop && data == 8'ha5 && seed == 8'h53 |-> stage == 8'ha6);
    c_early: cover property (@(posedge clk) stop && stage == 8'h56 && deliver == 8'h65);
endmodule
"""
    project = project_from(root, "task_effect", rtl)
    with project.open("a", encoding="utf-8") as options:
        options.write(profile + "option event_cnf compact-v3\n")
    for prop in ("p_effect", "p_sample"):
        evidence = root / prop
        result = claim("dev-prove-events", project, "--property", prop,
                       "--output-dir", evidence, cwd=root)
        assert result["status"] == "PROVEN"
        checked = claim("dev-verify-event-proof", project, "--property", prop,
                        "--evidence-dir", evidence, cwd=root)
        assert checked["status"] == "PROOF_REVALIDATED"
        for kind in ("initiation", "consecution", "safety"):
            assert "Q3A_PROOF_CHECK ACCEPTED" in run(
                "--check-drat", evidence / f"{kind}.cnf", evidence / f"{kind}.q3adrat",
                "--model-sha256", checked["certificate_model_sha256"], "--query-kind", f"pdr-{kind}",
                cwd=root, executable=CHECKER)
    for prop, expected in (("p_wrong", "FAIL"), ("c_early", "COVERED")):
        evidence = root / prop
        result = claim("dev-check-events", project, "--property", prop,
                       "--output-dir", evidence, "--frames", "2", cwd=root)
        assert result["status"] == expected and result["witness_revalidated"]
        assert claim("dev-verify-events", project, "--property", prop, "--evidence-dir", evidence,
                     cwd=root)["status"] == "REVALIDATED"


    sd = project_from(root, "sd_task_wrapper", """
module sd_task(input logic enabled, kick, input logic [15:0] count,
    input logic [5:0] code, input logic [31:0] argument,
    output logic start, output logic [15:0] precnt, output logic [5:0] cmd,
    output logic [31:0] arg);
    localparam logic [15:0] IDLE_COUNT = 16'h0000;
    task automatic set_cmd(input _start, input logic [15:0] _precnt = IDLE_COUNT,
        input logic [5:0] _cmd = 'b0, input logic [31:0] _arg = 'b0);
        start = _start;
        precnt = _precnt;
        cmd = _cmd;
        arg = _arg;
    endtask
    always_comb begin
        if (!enabled) set_cmd(1'b0);
        else if (count[0]) set_cmd(kick, , code, argument);
        else set_cmd(kick, count, code, argument);
    end
endmodule
module sd_task_wrapper(input logic clk, enable, request, input logic [15:0] delay_count,
    input logic [5:0] opcode, input logic [31:0] payload);
    logic start;
    (* mark_debug = "true" *) logic observed;
    logic [15:0] precnt;
    logic [5:0] cmd;
    logic [31:0] arg;
    sd_task leaf(.enabled(enable), .kick(request), .count(delay_count),
        .code(opcode), .argument(payload), .start(start), .precnt(precnt), .cmd(cmd), .arg(arg));
    always_ff @(posedge clk) observed <= start;
    p_command: assert property (@(posedge clk)
        {start, precnt, cmd, arg} ==
        (enable ? {request, (delay_count[0] ? 16'b0 : delay_count), opcode, payload} : 55'b0));
endmodule
""")
    with sd.open("a", encoding="utf-8") as options:
        options.write(profile)
    evidence = root / "sd-command"
    assert claim("dev-prove-events", sd, "--property", "p_command", "--output-dir", evidence,
                 cwd=root)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", sd, "--property", "p_command", "--evidence-dir", evidence,
                 cwd=root)["status"] == "PROOF_REVALIDATED"

    sd_source = sd.with_suffix(".sv")
    source = sd_source.read_text(encoding="utf-8")
    for old, new, diagnostic in (
        ("set_cmd(1'b0);", "set_cmd();", "missing required argument '_start'"),
        ("mark_debug", "blackbox", "unsupported synthesis attribute 'blackbox'"),
        ("_precnt = IDLE_COUNT", "_precnt = count", "count"),
    ):
        sd_source.write_text(source.replace(old, new), encoding="utf-8")
        outcome = subprocess.run([SOURCE, "dev-prove-events", sd, "--property", "p_command",
                                  "--output-dir", root / "sd-invalid"], cwd=root, capture_output=True,
                                 encoding="utf-8", timeout=60)
        assert outcome.returncode == 2 and diagnostic in outcome.stderr, outcome.stderr
    sd_source.write_text(source, encoding="utf-8")

    incompatible = (
        ("clocked_module_write", "always_ff @(posedge clk) write_value(a);",
         "task module write requires a writable packed signal in the calling combinational process"),
        ("conflicting_module_write", "always_comb write_value(a); assign y = !a;",
         "driver"),
        ("net_module_write", "always_comb write_value(a);",
         "procedural assignment to wire 'y'"),
    )
    for name, processes, diagnostic in incompatible:
        output_type = "wire" if name == "net_module_write" else "logic"
        rejected = project_from(root, name, f"""
module {name}(input logic clk, a, output {output_type} y);
    task automatic write_value(input logic d); y = d; endtask
    {processes}
    logic observed;
    always_ff @(posedge clk) observed <= a;
    p: assert property (@(posedge clk) y == a);
endmodule
""")
        with rejected.open("a", encoding="utf-8") as options:
            options.write(profile)
        outcome = subprocess.run([SOURCE, "dev-prove-events", rejected, "--property", "p",
                                  "--output-dir", root / name], cwd=root, capture_output=True,
                                 encoding="utf-8", timeout=60)
        assert outcome.returncode == 2 and diagnostic in outcome.stderr, outcome.stderr


def reject_unsupported_tasks(cwd):
    for name, declaration, process, diagnostic in (
        ("overlapping_task_outputs", "task automatic t(output logic a, b); a = 1'b0; b = 1'b1; endtask",
         "always_comb t(y, y);", "overlapping task copy-out targets"),
        ("incomplete_task_output", "task automatic t(input logic a, output logic b); if (a) b = a; endtask",
         "always_comb t(a, y);", "has a path without a complete output"),
        ("task_return_uninitialized_output",
         "task automatic t(input logic a, output logic b); if (a) return; b = 1'b0; endtask",
         "always_comb t(a, y);", "task return leaves output 'b' incompletely assigned"),
        ("task_return_partial_output",
         "task automatic t(output logic [1:0] b); b[0] = 1'b0; return; endtask",
         "always_comb t(y);", "task return leaves output 'b' incompletely assigned"),
        ("task_return_value", "task automatic t(output logic b); b = 1'b0; return b; endtask",
         "always_comb t(y);", "task return must not have a value"),
        ("task_uninitialized_output", "task automatic t(output logic b); b = !b; endtask",
         "always_comb t(y);", "read before a complete assignment"),
        ("task_write_to_clocked_state", "task automatic t(output logic b); b = 1'b1; endtask",
         "always_ff @(posedge clk) t(y);", "task copy-out target must be writable in the calling scope"),
        ("recursive_task", "task automatic t(output logic b); t(b); endtask",
         "always_comb t(y);", "recursive or excessively nested task call 't'"),
        ("task_bad_arity", "task automatic t(output logic b); b = 1'b0; endtask",
         "always_comb t(y, a);", "incorrect argument count in task call"),
        ("task_input_not_lvalue", "task automatic t(output logic b); b = 1'b0; endtask",
         "always_comb t(a && y);", "task output or inout requires a writable signal"),
        ("task_reference_argument", "task automatic t(ref logic b); b = 1'b0; endtask",
         "always_comb t(y);", "tasks support only input, output and inout arguments"),
        ("task_enumerated_output", """
            typedef enum logic {IDLE, BUSY} state_t;
            state_t state;
            task automatic t(output logic b); b = 1'b0; endtask
         """, "always_comb begin t(state); y = state; end", "task copy-out to enum storage"),
    ):
        project = project_from(cwd, name, f"""
module {name}(input logic clk, a, output logic y);
    {declaration}
    {process}
    p_check: assert property (@(posedge clk) y);
endmodule
""")
        result = subprocess.run(
            [SOURCE, "prove", project, "--engine", "bmc", "--property", "p_check", "--frames", "2"],
            cwd=cwd, capture_output=True, encoding="utf-8", timeout=60)
        assert result.returncode == 2 and diagnostic in result.stderr, result.stderr
        assert ".sv:" in result.stderr, result.stderr


def package_enums_across_ports(cwd):
    workspace = cwd / "enum-packages"
    workspace.mkdir()
    project = project_from(workspace, "enum_link", """
module relay import states::*; (input phase_alias_t incoming, output phase_t outgoing);
    assign outgoing = incoming == IDLE ? states::BUSY : incoming;
endmodule

module enum_link import states::IDLE; (input logic clk, en, input states::phase_t external_phase,
    output states::phase_alias_t observed, output logic [1:0] fixed_value);
    states::phase_t selected_phase;
    states::phase_t fixed_phase;
    assign selected_phase = en ? external_phase : IDLE;
    relay u_relay(.incoming(selected_phase), .outgoing(observed));
    relay u_fixed(.incoming(states::DONE), .outgoing(fixed_phase));
    assign fixed_value = fixed_phase;
    p_correspondence: assert property (@(posedge clk)
        observed == ((en && external_phase != 2'd0) ? external_phase : 2'd2)
        && fixed_value == 2'd3 && states::ALT_NEXT == 2'd2);
    p_mutation: assert property (@(posedge clk) !en |-> observed == states::IDLE);
endmodule
""")
    (workspace / "states.sv").write_text("""
package states;
    typedef enum logic [1:0] { IDLE, BUSY = 2'd2, DONE } phase_t;
    typedef phase_t phase_alias_t;
    typedef enum logic [1:0] { ALT_FIRST = 2'd1, ALT_NEXT = ALT_FIRST + 2'd1 } alternate_t;
endpackage
""", encoding="utf-8")
    original = project.read_text(encoding="utf-8")
    project.write_text(original.replace('source systemverilog "enum_link.sv"',
        'source systemverilog "states.sv"\nsource systemverilog "enum_link.sv"'), encoding="utf-8")
    args = ("prove", project, "--engine", "bmc", "--property")
    assert claim(*args, "p_correspondence", "--frames", "2", cwd=workspace,
                 code=1)["status"] == "BOUNDED_PASS"
    bundle = workspace / "enum-witness"
    assert claim(*args, "p_mutation", "--frames", "2", "--bundle-dir", bundle,
                 cwd=workspace)["status"] == "BOUNDED_FAIL"
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", bundle, "--require-source-model", cwd=workspace)


def reject_mismatched_enum_ports(cwd):
    for name, incoming, outgoing, diagnostic in (
        ("enum_input_mismatch", "foreign_value", "selected", "requires an actual of the same enum type"),
        ("enum_output_mismatch", "first::ZERO", "foreign_value", "requires a whole destination of the same enum type"),
    ):
        project = project_from(cwd, name, f"""
package first;
    typedef enum logic [1:0] {{ ZERO, ONE }} value_t;
endpackage
package second;
    typedef enum logic [1:0] {{ ZERO, ONE }} value_t;
endpackage
module exchange(input first::value_t i, output first::value_t o);
    assign o = i;
endmodule
module {name}(input logic clk, output logic almost);
    first::value_t selected;
    second::value_t foreign_value;
    exchange u(.i({incoming}), .o({outgoing}));
    assign almost = selected == first::ZERO;
    p_check: assert property (@(posedge clk) almost);
endmodule
""")
        result = subprocess.run(
            [SOURCE, "prove", project, "--engine", "bmc", "--property", "p_check", "--frames", "2"],
            cwd=cwd, capture_output=True, encoding="utf-8", timeout=60)
        assert result.returncode == 2 and diagnostic in result.stderr, result.stderr


def nested_packed_struct_hierarchy(cwd):
    workspace = cwd / "nested-fields"
    workspace.mkdir()
    project = project_from(workspace, "nested_fields", """
module frame_read(input data_types::frame_t input_frame, output logic negative, low_tag);
    assign negative = input_frame.payload.delta < 0;
    assign low_tag = input_frame.payload.tags[1];
endmodule
module nested_fields(input logic clk, en, input logic [5:0] raw,
    output data_types::frame_t composed, output logic negative, low_tag);
    always_comb begin
        composed.mark = raw[5];
        composed.payload.delta = raw[4:2];
        composed.payload.tags = raw[1:0];
        if (en) composed.payload.tags[1] = raw[5];
    end
    frame_read u(.input_frame(composed), .negative(negative), .low_tag(low_tag));
    p_layout: assert property (@(posedge clk) composed == {raw[5:1], (en ? raw[5] : raw[0])}
        && negative == raw[4] && low_tag == (en ? raw[5] : raw[0]));
    p_mutation: assert property (@(posedge clk) composed.payload.delta[2] == raw[5]);
endmodule
""")
    (workspace / "types.sv").write_text("""
package data_types;
    typedef struct packed { logic signed [2:0] delta; logic [0:1] tags; } payload_t;
    typedef struct packed { logic mark; payload_t payload; } frame_t;
endpackage
""", encoding="utf-8")
    original = project.read_text(encoding="utf-8")
    project.write_text(original.replace('source systemverilog "nested_fields.sv"',
        'source systemverilog "types.sv"\nsource systemverilog "nested_fields.sv"'), encoding="utf-8")
    args = ("prove", project, "--engine", "bmc", "--property")
    assert claim(*args, "p_layout", "--frames", "2", cwd=workspace, code=1)["status"] == "BOUNDED_PASS"
    bundle = workspace / "nested-witness"
    assert claim(*args, "p_mutation", "--frames", "2", "--bundle-dir", bundle,
                 cwd=workspace)["status"] == "BOUNDED_FAIL"
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", bundle, "--require-source-model", cwd=workspace)


def enum_fields_in_packed_structs(cwd):
    workspace = cwd / "enum-fields"
    workspace.mkdir()
    (workspace / "record_types.sv").write_text("""
package record_types;
    typedef enum logic [1:0] { IDLE = 2'd0, BUSY = 2'd2 } state_t;
    typedef state_t state_alias_t;
    typedef enum logic [1:0] { OTHER = 2'd2 } foreign_t;
    typedef enum { BELOW = -1, ZERO } signed_code_t;
    typedef struct packed { state_alias_t phase; signed_code_t code; } payload_t;
    typedef struct packed { logic valid; payload_t payload; } packet_t;
endpackage
""", encoding="utf-8")
    source = """
module relay(input record_types::state_t incoming, output record_types::state_t outgoing);
    assign outgoing = incoming;
endmodule
module enum_records(input logic clk, en, sel, output record_types::packet_t result,
    output logic negative, observed);
    record_types::packet_t candidate;
    typedef struct packed { record_types::state_t phase; } lane_t;
    lane_t [1:0] lanes;
    logic sampled;
    always_comb begin
        candidate.valid = 1'b1;
        candidate.payload.phase = en ? record_types::BUSY : record_types::IDLE;
        candidate.payload.code = record_types::BELOW;
        lanes[0].phase = record_types::IDLE;
        lanes[1].phase = record_types::IDLE;
        lanes[sel].phase = candidate.payload.phase;
    end
    relay u(.incoming(lanes[sel].phase), .outgoing(result.payload.phase));
    assign result.valid = candidate.valid;
    assign result.payload.code = candidate.payload.code;
    assign negative = result.payload.code < 0;
    assign observed = lanes[sel].phase == record_types::BUSY;
    always_ff @(posedge clk) sampled <= observed;
    p_layout: assert property (@(posedge clk) result == {1'b1, (en ? 2'd2 : 2'd0), 32'hffffffff}
        && negative && observed == en);
    p_mutation: assert property (@(posedge clk) !observed);
endmodule
"""
    project = project_from(workspace, "enum_records", source)
    manifest = project.read_text(encoding="utf-8")
    project.write_text(manifest.replace('source systemverilog "enum_records.sv"',
        'source systemverilog "record_types.sv"\nsource systemverilog "enum_records.sv"') +
        "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
        "option event_cnf compact-v1\n", encoding="utf-8")
    proof = workspace / "proof"
    assert claim("dev-prove-events", project, "--property", "p_layout", "--output-dir", proof,
                 cwd=workspace)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_layout",
                 "--evidence-dir", proof, cwd=workspace)["status"] == "PROOF_REVALIDATED"
    failure = workspace / "failure"
    assert claim("dev-check-events", project, "--property", "p_mutation",
                 "--output-dir", failure, "--frames", "1", cwd=workspace)["status"] == "FAIL"
    assert claim("dev-verify-events", project, "--property", "p_mutation",
                 "--evidence-dir", failure, cwd=workspace)["status"] == "REVALIDATED"

    variants = (
        ("en ? record_types::BUSY : record_types::IDLE", "en ? record_types::BUSY : record_types::OTHER",
         "enum assignment requires a value of the same enum type"),
        ("lanes[sel].phase = candidate.payload.phase", "lanes[sel].phase = 2'd2",
         "enum assignment requires a value of the same enum type"),
        (".incoming(lanes[sel].phase)", ".incoming(result.payload.code[1:0])",
         "requires an actual of the same enum type"),
        (".outgoing(result.payload.phase)", ".outgoing({result.payload.phase})",
         "enum output connection requires a whole destination of the same enum type"),
    )
    rtl = workspace / "enum_records.sv"
    for original, changed, diagnostic in variants:
        assert original in source
        rtl.write_text(source.replace(original, changed), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_layout",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def packed_constant_patterns(cwd):
    workspace = cwd / "packed-constant-patterns"
    workspace.mkdir()
    types = workspace / "types.sv"
    package = """
package record_types;
    localparam int W = 5;
    typedef enum logic [1:0] {IDLE = 2'd0, RUN = 2'd2} state_t;
    typedef enum logic [1:0] {FOREIGN = 2'd2} other_t;
    typedef struct packed {logic signed [W-1:0] offset; logic [0:2] mask;} data_t;
    typedef struct packed {logic flag; state_t phase; data_t data;} record_t;
    localparam record_t READY = '{data: '{mask: '1, offset: -2}, phase: RUN, flag: 1'b1};
    localparam data_t BLANK = '{default: '0};
    localparam data_t COPY = '{READY.data.offset, 3'b010};
    localparam int WIDTH = (6 * W + READY.data.mask[0]) / 6 + (13 % 4);
    localparam logic signed [7:0] QUOTIENT = -13 / 4;
    localparam logic signed [7:0] REMAINDER = -13 % 4;
    localparam logic [95:0] WIDE = 96'h1000_0000_0000_0000_0000_0000 / 96'd2;
    localparam int GUARDED = 1'b1 ? 2 : (1 / 0);
    typedef logic [2:1][0:2] matrix_t;
    typedef logic signed [3:0] nibble_t;
    typedef nibble_t [1:0] signed_rows_t;
    parameter matrix_t MATRIX = 6'b101011;
    parameter signed_rows_t SIGNED_ROWS = 8'h82;
    localparam int MATRIX_WIDTH = MATRIX[2][0] + 2;
    parameter record_t BANK[2] = '{READY, '{flag: 1'b0, phase: IDLE, data: '{default: '0}}};
    parameter record_t COPY_BANK[1:0] = BANK;
    parameter logic [3:0] DESCENDING[2:1] = '{4'ha, 4'h5};
    parameter logic [3:0] DEFAULTS[-1:0] = '{default: '1};
    localparam int BANK_WIDTH = BANK[0].data.mask[0] + 2;
endpackage
"""
    types.write_text(package, encoding="utf-8")
    project = project_from(workspace, "pattern_top", """
`define RECORD(X) X
module relay(input logic [0:2] i, output logic match);
    assign match = i == 3'b111;
endmodule
module phase_decode(input record_types::state_t phase, output logic busy);
    assign busy = phase == record_types::RUN;
endmodule
module pattern_top import record_types::READY, record_types::MATRIX, record_types::BANK;
    (input logic clk, row,
    output logic match, selected,
    output logic [record_types::WIDTH-1:0] value);
    localparam record_types::data_t LOCAL = `RECORD('{offset: -2, mask: 3'b110});
    relay u(.i(READY.data.mask), .match(match));
    logic [record_types::MATRIX_WIDTH-1:0] matrix_row;
    logic [record_types::BANK_WIDTH-1:0] bank_mask;
    logic bank_busy;
    assign matrix_row = MATRIX[1];
    assign selected = MATRIX[row ? 2 : 1][1];
    assign bank_mask = BANK[row].data.mask;
    phase_decode u_phase(.phase(BANK[row].phase), .busy(bank_busy));
    assign value = {LOCAL.mask[0], READY.data.mask[2], 4'b0110};
    logic captured;
    always_ff @(posedge clk) captured <= match;
    p_layout: assert property (@(posedge clk)
        READY == 11'b11011110111 && READY.data.offset < 0
        && record_types::COPY == 8'b11110010 && record_types::BLANK == 8'b0
        && LOCAL == 8'b11110110 && match && value == 6'b110110
        && record_types::QUOTIENT == -3 && record_types::REMAINDER == -1
        && record_types::WIDE == 96'h0800_0000_0000_0000_0000_0000
        && record_types::GUARDED == 2
        && MATRIX[2:1] == 6'b101011 && matrix_row == 3'b011 && selected == !row
        && record_types::SIGNED_ROWS[1] < 0 && record_types::SIGNED_ROWS[0] == 2
        && bank_mask == (row ? 3'b000 : 3'b111) && bank_busy == !row
        && record_types::COPY_BANK[1] == READY && record_types::COPY_BANK[0] == 11'b0
        && record_types::DESCENDING[2] == 4'ha && record_types::DESCENDING[1][0] == 1'b1
        && record_types::DEFAULTS[-1] == 4'hf);
    p_injected: assert property (@(posedge clk) bank_mask == 3'b111);
endmodule
""")
    manifest = project.read_text(encoding="utf-8").replace('source systemverilog "pattern_top.sv"',
        'source systemverilog "types.sv"\nsource systemverilog "pattern_top.sv"')
    project.write_text(manifest + "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n",
                       encoding="utf-8")
    proof = workspace / "proof"
    assert claim("dev-prove-events", project, "--property", "p_layout", "--output-dir", proof,
                 cwd=workspace)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_layout", "--evidence-dir", proof,
                 cwd=workspace)["status"] == "PROOF_REVALIDATED"
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "p_injected", "--output-dir", witness,
                 "--frames", "1", cwd=workspace)["status"] == "FAIL"
    assert claim("dev-verify-events", project, "--property", "p_injected", "--evidence-dir", witness,
                 cwd=workspace)["status"] == "REVALIDATED"

    for replacement, diagnostic in (
        ("phase: FOREIGN, flag: 1'b1", "requires a value of the same enum type"),
        ("phase: RUN, flag: 1'b1, flag: 1'b0", "duplicate assignment pattern field"),
        ("phase: RUN, ghost: 1'b1", "unknown assignment pattern field"),
        ("phase: RUN", "assignment pattern omits field"),
        ("phase: RUN, 1'b1", "assignment pattern mixes named and positional"),
    ):
        types.write_text(package.replace("phase: RUN, flag: 1'b1", replacement), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_layout",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr

    types.write_text(package.replace("-13 / 4", "-13 / 0"), encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_layout",
                               "--output-dir", workspace / "invalid"], cwd=workspace,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "division by zero in a constant expression" in rejected.stderr, rejected.stderr

    for source_text, replacement, diagnostic in (
        ("DESCENDING[2:1] = '{4'ha, 4'h5}", "DESCENDING[2:1] = '{4'ha}", "one positional value per element"),
        ("COPY_BANK[1:0] = BANK", "COPY_BANK[2:0] = BANK", "requires a shape-compatible array"),
        ("MATRIX_WIDTH = MATRIX[2][0]", "MATRIX_WIDTH = MATRIX[3][0]", "outside the declared packed range"),
    ):
        types.write_text(package.replace(source_text, replacement), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_layout",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def unpacked_array_ports(cwd):
    workspace = cwd / "unpacked-ports"
    workspace.mkdir()
    source = """
package port_types;
    typedef struct packed {logic valid; logic [2:0] data;} entry_t;
    localparam entry_t PRESET[2] = '{4'h3, 4'hd};
endpackage
module pass_array(input port_types::entry_t incoming[1:0], output port_types::entry_t outgoing[2]);
    port_types::entry_t staged[2];
    assign staged[0] = incoming[1];
    assign staged[1] = incoming[0];
    assign outgoing[0] = staged[0];
    assign outgoing[1] = staged[1];
endmodule
module decode_array(input port_types::entry_t data[2], input logic idx, output logic [3:0] word);
    assign word = data[idx];
endmodule
module unpacked_ports(input logic clk, sel, input port_types::entry_t incoming[2],
    input logic [7:0] packed_word, output port_types::entry_t outgoing[1:0],
    output logic [2:0] payload, output logic [3:0] constant_word);
    pass_array u_pass(.incoming(incoming), .outgoing(outgoing));
    decode_array u_decode(.data(port_types::PRESET), .idx(sel), .word(constant_word));
    assign payload = outgoing[sel].data;
    logic captured;
    always_ff @(posedge clk) captured <= incoming[sel].valid;
    p_layout: assert property (@(posedge clk)
        outgoing[1] == incoming[0] && outgoing[0] == incoming[1]
        && payload == (sel ? incoming[0].data : incoming[1].data)
        && constant_word == (sel ? 4'hd : 4'h3));
    p_injected: assert property (@(posedge clk) constant_word == 4'h3);
endmodule
"""
    project = project_from(workspace, "unpacked_ports", source)
    manifest = project.read_text(encoding="utf-8")
    project.write_text(manifest + "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v1\n", encoding="utf-8")
    proof = workspace / "proof"
    assert claim("dev-prove-events", project, "--property", "p_layout", "--output-dir", proof,
                 cwd=workspace)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_layout", "--evidence-dir", proof,
                 cwd=workspace)["status"] == "PROOF_REVALIDATED"
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "p_injected", "--output-dir", witness,
                 "--frames", "1", cwd=workspace)["status"] == "FAIL"
    assert claim("dev-verify-events", project, "--property", "p_injected", "--evidence-dir", witness,
                 cwd=workspace)["status"] == "REVALIDATED"
    rtl = workspace / "unpacked_ports.sv"
    for original, replacement, diagnostic in (
        (".incoming(incoming)", ".incoming(packed_word)", "requires a whole shape-compatible array"),
        (".outgoing(outgoing)", ".outgoing(outgoing[1])", "requires a whole shape-compatible array"),
        ("= outgoing[sel].data", "= outgoing[1:0]", "requires a single element index"),
        ("outgoing[0] = staged[0]", "outgoing = 8'd0", "requires a layout-compatible array"),
    ):
        rtl.write_text(source.replace(original, replacement), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_layout",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


    four_state_source = source.replace(
        "    p_injected: assert property (@(posedge clk) constant_word == 4'h3);",
        """    port_types::entry_t swapped[2];
    assign swapped = '{incoming[1], incoming[0]};
    FourState_A: assert property (@(posedge clk)
        outgoing[1] === incoming[0] && outgoing[0] === incoming[1]
        && swapped[0] === incoming[1] && swapped[1] === incoming[0]
        && incoming[2] === 4'bx
        && ((sel === 1'b0) ? payload === incoming[1].data && constant_word === 4'h3 :
            (sel === 1'b1) ? payload === incoming[0].data && constant_word === 4'hd :
            payload === 3'bx && constant_word === 4'bx));
    Preserve_C: cover property (@(posedge clk)
        incoming[0] === 4'bx01z && incoming[1] === 4'bz10x && sel === 1'b0
        && outgoing[1] === 4'bx01z && outgoing[0] === 4'bz10x);""")
    rtl.write_text(four_state_source, encoding="utf-8")
    project.write_text(manifest + "option profile Q3A-FOUR-STATE-DEVELOPMENT\n", encoding="utf-8")
    proof = workspace / "four-state-proof"
    args = (project, "--property", "FourState_A", "--evidence-dir", proof, "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "REVALIDATED"
    assert "Q3A_PROOF_CHECK ACCEPTED" in run(
        "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
        "--model-sha256", checked["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
        cwd=workspace, executable=CHECKER)
    args = (project, "--property", "Preserve_C", "--evidence-dir", workspace / "four-state-witness",
            "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "COVERED"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "COVERED" and checked["source_replayed"], checked
    rtl.write_text(four_state_source.replace(".incoming(incoming)", ".incoming(packed_word)"), encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-prove-four-state", project, "--property", "FourState_A",
                               "--evidence-dir", workspace / "invalid-four-state", "--steps", "1"],
                              cwd=workspace, capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "requires a whole shape-compatible array" in rejected.stderr, rejected.stderr


def automatic_function_typed_inputs(cwd):
    workspace = cwd / "function-typed-inputs"
    workspace.mkdir()
    source = """
`define UNUSED_NAMED_CAST(TYPE, VALUE) TYPE'(VALUE)
`define UNUSED_WIDTH_CAST(VALUE) 3'(VALUE)
package function_types;
    localparam int W = 3;
    typedef enum logic [1:0] {IDLE=2'd0, BUSY=2'd2} phase_t;
    typedef enum logic [1:0] {FOREIGN=2'd2} other_t;
    typedef struct packed {
        phase_t phase;
        logic signed [W-1:0] offset;
        logic [0:2] payload;
    } record_t;
    function automatic logic is_busy(phase_t phase);
        return phase == BUSY;
    endfunction
endpackage
module typed_function(input logic clk, sel, input function_types::record_t sample,
    input function_types::phase_t phases[2], output logic [4:0] encoded);
    function automatic logic [4:0] encode(function_types::record_t record_value,
                                          function_types::phase_t requested);
        logic negative = record_value.offset < 0, previous = function_types::is_busy(record_value.phase);
        record_value.phase = requested;
        return {function_types::is_busy(record_value.phase), negative, previous, record_value.payload[0:1]};
    endfunction
    if (1) begin : g_config
        for (genvar index = 0; index < 1; index++) begin : g_encode
            assign encoded = encode(sample, sel ? phases[1] : function_types::BUSY);
        end
    end
    logic captured;
    always_ff @(posedge clk) captured <= encoded[4];
    p_layout: assert property (@(posedge clk)
        encoded == {(!sel || phases[1] == function_types::BUSY), sample.offset[2],
                    (sample.phase == function_types::BUSY), sample.payload[0:1]});
    p_injected: assert property (@(posedge clk) encoded[4]);
endmodule
"""
    project = project_from(workspace, "typed_function", source)
    manifest = project.read_text(encoding="utf-8")
    project.write_text(manifest + "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v1\n", encoding="utf-8")
    proof = workspace / "proof"
    assert claim("dev-prove-events", project, "--property", "p_layout", "--output-dir", proof,
                 cwd=workspace)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_layout", "--evidence-dir", proof,
                 cwd=workspace)["status"] == "PROOF_REVALIDATED"
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "p_injected", "--output-dir", witness,
                 "--frames", "1", cwd=workspace)["status"] == "FAIL"
    assert claim("dev-verify-events", project, "--property", "p_injected", "--evidence-dir", witness,
                 cwd=workspace)["status"] == "REVALIDATED"
    rtl = workspace / "typed_function.sv"
    for original, replacement, diagnostic in (
        ("sel ? phases[1] : function_types::BUSY", "sel ? phases[1] : function_types::FOREIGN",
         "function argument 'requested' requires a value of the same enum type"),
        ("record_value.phase = requested", "record_value.phase = 2'd2",
         "enum assignment requires a value of the same enum type"),
        ("is_busy(record_value.phase)", "is_busy(record_value.phase[0])",
         "function argument 'phase' requires a value of the same enum type"),
    ):
        rtl.write_text(source.replace(original, replacement), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_layout",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def automatic_task_typed_arguments(cwd):
    workspace = cwd / "task-typed-arguments"
    workspace.mkdir()
    source = """
package task_types;
    typedef enum logic [1:0] {IDLE=2'd0, ACTIVE=2'd2} phase_t;
    typedef enum logic [1:0] {OTHER=2'd2} foreign_t;
    typedef struct packed {phase_t phase; logic signed [2:0] delta;} header_t;
    typedef struct packed {header_t header; logic [0:2] data;} packet_t;
    typedef logic [1:0][0:2] lanes_t;
    typedef struct packed signed {logic [2:0] data;} signed_word_t;
endpackage
module typed_tasks(input logic clk, stop, input task_types::packet_t incoming,
    output task_types::packet_t result, registered_result, output logic [5:0] widened,
    output task_types::lanes_t lanes_out);
    import task_types::*;
    task automatic known_phase(input phase_t old_phase, output phase_t next_phase);
        next_phase = (old_phase == ACTIVE) ? IDLE : ACTIVE;
    endtask
    task automatic rewrite(input packet_t original, inout packet_t updated);
        known_phase(original.header.phase, updated.header.phase);
        if (stop) return;
        updated.data = original.data ^ {3{original.header.delta < 0}};
    endtask
    task automatic copy_packet(input packet_t original, output packet_t copy);
        copy.header = original.header;
        copy.data = original.data;
    endtask
    task automatic signed_value(input logic [2:0] data, output signed_word_t value);
        value.data = data;
    endtask
    task automatic split_lanes(input packet_t original, output lanes_t result_lanes);
        result_lanes[1] = original.header.delta;
        result_lanes[0] = original.data;
    endtask
    always_comb begin
        result = incoming;
        rewrite(result, result);
        signed_value(incoming.header.delta, widened);
        split_lanes(incoming, lanes_out);
    end
    always_ff @(posedge clk) begin
        packet_t local_packet;
        copy_packet(result, local_packet);
        registered_result <= local_packet;
    end
    p_comb: assert property (@(posedge clk)
        result.header.phase == ((incoming.header.phase == ACTIVE) ? IDLE : ACTIVE) &&
        result.header.delta == incoming.header.delta &&
        result.data == (incoming.data ^ {3{!stop && incoming.header.delta[2]}}) &&
        widened == {{3{incoming.header.delta[2]}},incoming.header.delta} &&
        lanes_out == {incoming.header.delta,incoming.data});
    p_clk: assert property (@(posedge clk) 1'b1 |=> registered_result == $past(result));
    c_early: cover property (@(posedge clk)
        stop && incoming.header.phase == ACTIVE && result.header.phase == IDLE &&
        widened == 6'b111101);
endmodule
"""
    project = project_from(workspace, "typed_tasks", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    for name in ("p_comb", "p_clk"):
        proof = workspace / name
        assert claim("dev-prove-events", project, "--property", name, "--output-dir", proof,
                     cwd=workspace)["status"] == "PROVEN"
        checked = claim("dev-verify-event-proof", project, "--property", name, "--evidence-dir", proof,
                        cwd=workspace)
        assert checked["status"] == "PROOF_REVALIDATED"
        for kind in ("initiation", "consecution", "safety"):
            assert "Q3A_PROOF_CHECK ACCEPTED" in run(
                "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
                "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
                cwd=workspace, executable=CHECKER)
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "c_early", "--output-dir", witness,
                 "--frames", "2", cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_early", "--evidence-dir", witness,
                 cwd=workspace)["status"] == "REVALIDATED"
    rtl = workspace / "typed_tasks.sv"
    for original, replacement, diagnostic in (
        ("known_phase(original.header.phase,", "known_phase(OTHER,",
         "task argument 'old_phase' requires a value of the same enum type"),
        ("output phase_t next_phase", "output foreign_t next_phase",
         "task copy-out requires a destination of the same enum type"),
        ("updated.header.phase);", "updated.header.phase[0]);",
         "task copy-out requires a whole enum destination"),
        ("copy.data = original.data;", "if (stop) return; copy.data = original.data;",
         "task return leaves output 'copy' incompletely assigned"),
        ("copy.header = original.header;", "copy.header = copy.header;",
         "read before the selected bits are assigned"),
    ):
        rtl.write_text(source.replace(original, replacement), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_comb",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def fixed_array_foreach(cwd):
    workspace = cwd / "fixed-array-foreach"
    workspace.mkdir()
    source = """
package loop_patterns;
    localparam logic [1:0] FLAGS [2:3] = '{2'b01, 2'b11};
endpackage
module foreach_probe(input logic clk, enable,
    input logic [0:2] d, input logic [1:0] words [3:1],
    input logic [-1:1] ascending,
    output logic [5:0] ordered, output logic [1:0] omitted,
    output logic [2:0] reversed, memory_order, registered,
    output logic [3:0] constant_order);
    logic memory [3:1];
    logic [0:2][1:0] packed_words;
    assign packed_words = {words[3], words[2], words[1]};
    always_comb begin
        ordered = '0;
        foreach (words[row,col]) ordered = {ordered[4:0], words[row][col]};
        foreach (words[,bit_pos]) omitted[bit_pos] = words[2][bit_pos];
        foreach (ascending[lane]) reversed[1-lane] = ascending[lane];
        memory_order = '0;
        foreach (memory[cell_index]) memory_order = {memory_order[1:0], memory[cell_index]};
        constant_order = '0;
        foreach (loop_patterns::FLAGS[k]) constant_order = {constant_order[1:0], loop_patterns::FLAGS[k]};
    end
    always_ff @(posedge clk) begin
        if (enable) begin
            memory[3] <= d[0];
            memory[2] <= d[1];
            memory[1] <= d[2];
        end
        foreach (packed_words[outer,inner]) begin
            if (inner == 0) registered[2-outer] <= packed_words[outer][inner];
            else registered[2-outer] <= d[outer];
        end
    end
    p_comb: assert property (@(posedge clk)
        ordered == {words[3],words[2],words[1]} && omitted == words[2] &&
        reversed == {ascending[-1],ascending[0],ascending[1]} && constant_order == 4'b0111);
    p_reg: assert property (@(posedge clk) 1'b1 |=>
        registered == $past({words[3][0],words[2][0],words[1][0]}));
    p_mem: assert property (@(posedge clk) enable |=> memory_order == $past(d));
    c_order: cover property (@(posedge clk) enable ##1 memory_order == 3'b101 && ordered == 6'b011100);
endmodule
"""
    project = project_from(workspace, "foreach_probe", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    for name in ("p_comb", "p_reg", "p_mem"):
        proof = workspace / name
        assert claim("dev-prove-events", project, "--property", name, "--output-dir", proof,
                     cwd=workspace)["status"] == "PROVEN"
        checked = claim("dev-verify-event-proof", project, "--property", name, "--evidence-dir", proof,
                        cwd=workspace)
        assert checked["status"] == "PROOF_REVALIDATED"
        for kind in ("initiation", "consecution", "safety"):
            assert "Q3A_PROOF_CHECK ACCEPTED" in run(
                "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
                "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
                cwd=workspace, executable=CHECKER)
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "c_order", "--output-dir", witness,
                 "--frames", "4", cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_order", "--evidence-dir", witness,
                 cwd=workspace)["status"] == "REVALIDATED"
    rtl = workspace / "foreach_probe.sv"
    for original, replacement, diagnostic in (
        ("words[row,col]", "words[row,row]", "conflicts with the array name or another index"),
        ("words[row,col]", "words[row,col,extra]", "supported fixed array dimension"),
        ("words[row,col]", "enable[row,col]", "supported fixed array dimension"),
        ("ordered = {ordered[4:0], words[row][col]};", "row = 3;", "foreach index 'row' is read-only"),
    ):
        rtl.write_text(source.replace(original, replacement), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_comb",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def fixed_loop_jumps(cwd):
    workspace = cwd / "fixed-loop-jumps"
    workspace.mkdir()
    source = """
module loop_jumps(input logic clk, input logic [2:0] hit, skip,
    input logic first_row, second_row,
    output logic [2:0] visited, completed, output logic [1:0] final_index, selected,
    output logic [3:0] updates, grid, output logic [1:0] nested);
    logic [2:0] stop;
    logic [1:0][1:0] shape;
    logic [3:0] expected_updates;
    assign stop = hit & ~skip;
    assign shape = '0;
    assign expected_updates = {1'b1, hit[2] || skip[2],
        !stop[2] && (hit[1] || skip[1]),
        !stop[2] && !stop[1] && (hit[0] || skip[0])};
    function automatic logic [1:0] find(input logic [2:0] h, s);
        for (int i = 0; i < 3; i++) begin
            if (s[i]) continue;
            if (!h[i]) begin
                if (i == 2) break;
                continue;
            end
            return i;
        end
        return 2'd3;
    endfunction
    assign selected = find(hit, skip);
    always_comb begin
        int i;
        visited = '0;
        completed = '0;
        for (i = 0; i < 3; i++) begin
            if (skip[i]) continue;
            visited[i] = 1'b1;
            if (hit[i]) break;
            completed[i] = 1'b1;
        end
        final_index = i[1:0];
        nested = '0;
        for (int row = 0; row < 2; row++) begin
            for (int col = 0; col < 2; col++) begin
                if (row == 0 ? first_row : second_row) break;
                nested[row] = 1'b1;
                continue;
            end
        end
        grid = '0;
        foreach (shape[outer,inner]) begin
            if (outer == 1 && inner == 0) continue;
            grid[2*outer+inner] = 1'b1;
            if (outer == 1 && first_row) break;
        end
    end
    always_ff @(posedge clk) begin
        updates <= '0;
        foreach (hit[idx]) begin
            updates[idx] <= 1'b1;
            case ({skip[idx],hit[idx]})
                2'b01: break;
                2'b10,2'b11: continue;
                default: updates[idx] <= 1'b0;
            endcase
        end
        updates[3] <= 1'b1;
    end
    p_comb: assert property (@(posedge clk)
        visited == {(!skip[2] && !(|stop[1:0])),(!skip[1] && !stop[0]),!skip[0]} &&
        completed == (visited & ~hit) &&
        final_index == (stop[0]?2'd0:stop[1]?2'd1:stop[2]?2'd2:2'd3) &&
        selected == final_index && nested == {!second_row,!first_row} &&
        grid == (first_row ? 4'b1000 : 4'b1011));
    p_clocked: assert property (@(posedge clk) 1'b1 |=> updates == $past(expected_updates));
    c_jump: cover property (@(posedge clk) (hit == 3'b110 && skip == 3'b100)
        ##1 updates == 4'b1110);
endmodule
"""
    project = project_from(workspace, "loop_jumps", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    for name in ("p_comb", "p_clocked"):
        proof = workspace / name
        assert claim("dev-prove-events", project, "--property", name, "--output-dir", proof,
                     cwd=workspace)["status"] == "PROVEN"
        checked = claim("dev-verify-event-proof", project, "--property", name, "--evidence-dir", proof,
                        cwd=workspace)
        assert checked["status"] == "PROOF_REVALIDATED"
        for kind in ("initiation", "consecution", "safety"):
            assert "Q3A_PROOF_CHECK ACCEPTED" in run(
                "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
                "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
                cwd=workspace, executable=CHECKER)
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "c_jump", "--output-dir", witness,
                 "--frames", "4", cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_jump", "--evidence-dir", witness,
                 cwd=workspace)["status"] == "REVALIDATED"
    rtl = workspace / "loop_jumps.sv"
    for keyword in ("break", "continue"):
        rtl.write_text(source.replace("updates[3] <= 1'b1;", keyword + ";"), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_comb",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and f"{keyword} requires an enclosing procedural loop" in rejected.stderr


def compact_symbolic_loop_jumps(cwd):
    workspace = cwd / "compact-loop-jumps"
    workspace.mkdir()
    project = project_from(workspace, "compact_jumps", """
module compact_jumps(input logic clk, input logic [127:0] requests,
                     output logic found, none, anchor);
    always_ff @(posedge clk) begin anchor <= requests[0]; end
    always_comb begin
        found = 1'b0;
        for (int i=0; i<128; i++) begin
            if (requests[i]) begin
                found = 1'b1;
                break;
            end
        end
    end
    always_comb begin
        none = 1'b1;
        foreach (requests[i]) begin
            if (requests[i]) begin
                none = 1'b0;
                break;
            end
        end
    end
    p_scan: assert property (@(posedge clk) found == (|requests) && none == !(|requests));
    c_last: cover property (@(posedge clk) requests == 128'h80000000000000000000000000000000 &&
                                          found && !none);
endmodule
""")
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
        manifest.write("option event_cnf compact-v6\n")
    proof = workspace / "proof"
    assert claim("dev-prove-events", project, "--property", "p_scan", "--output-dir", proof,
                 cwd=workspace)["status"] == "PROVEN"
    checked = claim("dev-verify-event-proof", project, "--property", "p_scan", "--evidence-dir", proof,
                    cwd=workspace)
    assert checked["status"] == "PROOF_REVALIDATED"
    for kind in ("initiation", "consecution", "safety"):
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
            "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
            cwd=workspace, executable=CHECKER)
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "c_last", "--output-dir", witness,
                 "--frames", "2", cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_last", "--evidence-dir", witness,
                 cwd=workspace)["status"] == "REVALIDATED"


def dynamic_packed_reads_in_early_exit_loops(cwd, encoding):
    workspace = cwd / ("loop-packed-reads-" + encoding)
    workspace.mkdir()
    project = project_from(workspace, "loop_packed_reads", """
module loop_packed_reads(input logic clk, input logic [1:0] sel, select_vec,
                         input logic bank, input logic [2:0] requests,
                         input logic [3:0][2:0] descending,
                         input logic [0:3][2:0] ascending,
                         input logic [0:1][3:0] banks,
                         output logic [6:0] observed, output logic anchor);
    logic [6:0] expected;
    always_ff @(posedge clk) begin anchor <= requests[0]; end
    always_comb begin
        observed = '0;
        for (int i=0; i<3; i++) begin
            if (requests[i]) begin
                observed = {ascending[sel], descending[sel], banks[bank][select_vec]};
                break;
            end
        end
    end
    always_comb begin
        case (sel)
            2'd0: expected[6:1] = {ascending[0], descending[0]};
            2'd1: expected[6:1] = {ascending[1], descending[1]};
            2'd2: expected[6:1] = {ascending[2], descending[2]};
            default: expected[6:1] = {ascending[3], descending[3]};
        endcase
        case (select_vec)
            2'd0: expected[0] = bank ? banks[1][0] : banks[0][0];
            2'd1: expected[0] = bank ? banks[1][1] : banks[0][1];
            2'd2: expected[0] = bank ? banks[1][2] : banks[0][2];
            default: expected[0] = bank ? banks[1][3] : banks[0][3];
        endcase
    end
    p_read: assert property (@(posedge clk) observed == ((|requests) ? expected : 7'b0));
    c_match: cover property (@(posedge clk) requests == 3'b100 && sel == 2'd3 &&
                                          bank && select_vec == 2'd2 && observed == 7'b1010101);
endmodule
""")
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       f"option event_cnf {encoding}\n")
    proof = workspace / "proof"
    assert claim("dev-prove-events", project, "--property", "p_read", "--output-dir", proof,
                 cwd=workspace)["status"] == "PROVEN"
    checked = claim("dev-verify-event-proof", project, "--property", "p_read", "--evidence-dir", proof,
                    cwd=workspace)
    assert checked["status"] == "PROOF_REVALIDATED"
    for kind in ("initiation", "consecution", "safety"):
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
            "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
            cwd=workspace, executable=CHECKER)
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "c_match", "--output-dir", witness,
                 "--frames", "2", cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_match", "--evidence-dir", witness,
                 cwd=workspace)["status"] == "REVALIDATED"


def packed_streaming(cwd):
    workspace = cwd / "packed-streaming"
    workspace.mkdir()
    source = """
module streaming_probe(input logic clk, input logic [5:0] word,
    input logic [3:0][2:0] matrix, output logic [7:0] padded,
    output logic [5:0] ordered, bit_reversed, nested, output logic [11:0] column);
    localparam int Slice = 3;
    typedef logic [3:0][Slice-1:0] column_t;
    function automatic column_t reverse(column_t value);
        return {<<Slice{value}};
    endfunction
    always_comb begin
        padded = {<<4{word}};
        ordered = {>>2{word[5:2],word[1:0]}};
        bit_reversed = {<<{word}};
        nested = {<<2{{<<{word}}}};
    end
    assign column = reverse(matrix);
    logic anchor;
    always_ff @(posedge clk) begin anchor <= column[0]; end
    p_stream: assert property (@(posedge clk)
        padded == {word[3:0],word[5:4],2'b0} && ordered == word &&
        bit_reversed == {word[0],word[1],word[2],word[3],word[4],word[5]} &&
        nested == {word[4],word[5],word[2],word[3],word[0],word[1]} &&
        column == {matrix[0],matrix[1],matrix[2],matrix[3]});
    c_partial: cover property (@(posedge clk) word == 6'b110101 && padded == 8'h5c);
endmodule
"""
    project = project_from(workspace, "streaming_probe", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v6\n")
    proof = workspace / "proof"
    assert claim("dev-prove-events", project, "--property", "p_stream", "--output-dir", proof,
                 cwd=workspace)["status"] == "PROVEN"
    checked = claim("dev-verify-event-proof", project, "--property", "p_stream", "--evidence-dir", proof,
                    cwd=workspace)
    assert checked["status"] == "PROOF_REVALIDATED"
    for kind in ("initiation", "consecution", "safety"):
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
            "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
            cwd=workspace, executable=CHECKER)
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "c_partial", "--output-dir", witness,
                 "--frames", "2", cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_partial", "--evidence-dir", witness,
                 cwd=workspace)["status"] == "REVALIDATED"
    for original, replacement, diagnostic in (
        ("logic [7:0] padded", "logic [4:0] padded", "streaming source is wider"),
        ("{<<4{word}}", "{<<0{word}}", "streaming slice size must be positive"),
        ("{<<4{word}}", "{<<4{word}} + 8'd1", "packed streaming requires a fixed-width assignment"),
    ):
        (workspace / "streaming_probe.sv").write_text(source.replace(original, replacement), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_stream",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def generate_local_functions(cwd):
    workspace = cwd / "generate-local-functions"
    workspace.mkdir()
    source = """
module generated_function_child(input logic [3:0] din, output logic [3:0] dout);
    if (1) begin : g_child
        function automatic logic [3:0] helper(input logic [3:0] value);
            return value ^ 4'b1010;
        endfunction
        assign dout = helper(din);
    end
endmodule

module generated_function_probe(input logic clk, input logic [3:0] din);
    localparam logic [3:0] Mask = 4'b0001;
    function automatic logic [3:0] mod_helper(input logic [3:0] value);
        return value ^ Mask;
    endfunction
    logic [1:0][3:0] result;
    for (genvar i = 0; i < 2; i++) begin : g_lane
        localparam int Width = i + 2;
        typedef logic [Width-1:0] lane_t;
        function automatic lane_t encode(input lane_t value);
            return leaf(value);
        endfunction
        function automatic lane_t leaf(input lane_t value);
            return value ^ Mask;
        endfunction
        localparam lane_t Mask = i + 2;
        if (1) begin : g_inner
            localparam lane_t Mask = 1;
            function automatic lane_t leaf(input lane_t value);
                return value ^ Mask;
            endfunction
            always_comb begin
                result[i] = {((4-Width)'(mod_helper(din))), encode(din) ^ leaf(din)};
            end
        end else begin : g_inactive
            function automatic lane_t encode(input lane_t value);
                return unimplemented(value);
            endfunction
        end : g_inactive
    end : g_lane
    logic [3:0] child_result;
    generated_function_child u_child(.din(din), .dout(child_result));
    logic anchor;
    always_ff @(posedge clk) begin anchor <= result[0][0]; end
    p_scope: assert property (@(posedge clk)
        result[0] == {din[1:0] ^ 2'b01, 2'b11} &&
        result[1] == {din[0] ^ 1'b1, 3'b010} &&
        child_result == (din ^ 4'b1010));
    c_scope: cover property (@(posedge clk) din == 4'b1100 && result[1] == 4'b1010);
endmodule
"""
    project = project_from(workspace, "generated_function_probe", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v6\n")
    proof = workspace / "proof"
    assert claim("dev-prove-events", project, "--property", "p_scope", "--output-dir", proof,
                 cwd=workspace)["status"] == "PROVEN"
    checked = claim("dev-verify-event-proof", project, "--property", "p_scope", "--evidence-dir", proof,
                    cwd=workspace)
    assert checked["status"] == "PROOF_REVALIDATED"
    for kind in ("initiation", "consecution", "safety"):
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
            "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
            cwd=workspace, executable=CHECKER)
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "c_scope", "--output-dir", witness,
                 "--frames", "2", cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_scope", "--evidence-dir", witness,
                 cwd=workspace)["status"] == "REVALIDATED"
    for original, replacement, diagnostic in (
        ("return leaf(value);", "return encode(value);", "recursive or excessively nested function call"),
        ("end : g_lane", "end : wrong_lane", "generate end block label differs from declaration"),
        ("anchor <= result[0][0]", "anchor <= encode(din)", "unsupported function call 'encode'"),
        ("lane_t Mask = i + 2", "lane_t leaf = i + 2", "duplicate generate-local declaration 'leaf'"),
        ("if (1) begin : g_child", "if (1)", "generate-local function requires a begin/end generate block"),
        ("localparam lane_t Mask = 1;", "localparam lane_t Mask = 1, encode = 0;",
         "generate-scope function call conflicts with a value named 'encode'"),
    ):
        (workspace / "generated_function_probe.sv").write_text(
            source.replace(original, replacement), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_scope",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def constant_division_remainder(cwd):
    workspace = cwd / "constant-division"
    workspace.mkdir()
    source = """
module division_probe(input logic clk, input logic [3:0][3:0] word);
    localparam int Lanes = 4;
    typedef logic [3:0][3:0] column_t;
    function automatic column_t rotate(column_t value, integer shift);
        column_t rotated;
        for (int lane = 0; lane < Lanes; lane++) begin
            rotated[(lane + shift) % Lanes] = value[lane];
        end
        return rotated;
    endfunction
    logic [15:0] result;
    logic signed [7:0] quotient, remainder;
    logic [79:0] wide;
    logic [7:0] mixed;
    assign result = rotate(word, Lanes/2);
    assign quotient = -8'sd7 / 8'sd3;
    assign remainder = -8'sd7 % 8'sd3;
    assign wide = 80'h80000000000000000000 / 80'd8;
    assign mixed = -8'sd7 / 8'd3;
    logic anchor;
    always_ff @(posedge clk) begin anchor <= result[0]; end
    p_div: assert property (@(posedge clk)
        result == {word[1],word[0],word[3],word[2]} &&
        quotient == -8'sd2 && remainder == -8'sd1 &&
        wide == 80'h10000000000000000000 && mixed == 8'd83 &&
        (8'd19 % 8'd5) == 8'd4);
    c_div: cover property (@(posedge clk) word == 16'h1234 && result == 16'h3412);
endmodule
"""
    project = project_from(workspace, "division_probe", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v6\n")
    proof = workspace / "proof"
    result = claim("dev-prove-events", project, "--property", "p_div", "--output-dir", proof,
                   cwd=workspace)
    assert result["status"] == "PROVEN", result
    checked = claim("dev-verify-event-proof", project, "--property", "p_div", "--evidence-dir", proof,
                    cwd=workspace)
    assert checked["status"] == "PROOF_REVALIDATED"
    for kind in ("initiation", "consecution", "safety"):
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
            "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
            cwd=workspace, executable=CHECKER)
    for before, after, diagnostic in (
        ("-8'sd7 / 8'sd3", "word[0] / 8'sd3", "requires constant operands"),
        ("-8'sd7 / 8'sd3", "-8'sd7 / word[0]", "requires constant operands"),
        ("-8'sd7 % 8'sd3", "-8'sd7 % 8'sd0", "remainder by zero"),
    ):
        (workspace / "division_probe.sv").write_text(source.replace(before, after), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_div",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr
    (workspace / "division_probe.sv").write_text(source, encoding="utf-8")
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "c_div", "--output-dir", witness,
                 "--frames", "2", cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_div", "--evidence-dir", witness,
                 cwd=workspace)["status"] == "REVALIDATED"


def packed_array_constant_patterns(cwd):
    workspace = cwd / "packed-param-pattern-probe"
    workspace.mkdir()
    source = """
package pattern_pkg;
    localparam logic [3:0] First = 4'h9;
    localparam logic [0:3][3:0] Table = '{First, 4'h2, 4'h8, 4'h3};
    localparam logic [1:0][0:1][3:0] Matrix = '{'{4'hF, 4'h0}, '{4'h4, 4'hB}};
    localparam logic [2:0][3:0] Fill = '{default: 4'hC};
    localparam logic [3:0] Bits = '{1'b1, 1'b0, 1'b1, 1'b0};
endpackage

module packed_pattern_probe(input logic clk, input logic [1:0] idx);
    logic [3:0] result;
    logic anchor;
    assign result = pattern_pkg::Table[idx];
    always_ff @(posedge clk) begin anchor <= result[0]; end
    p_pattern: assert property (@(posedge clk)
        result == (idx == 2'd0 ? 4'h9 : idx == 2'd1 ? 4'h2 : idx == 2'd2 ? 4'h8 : 4'h3) &&
        pattern_pkg::Matrix[1][0] == 4'hF && pattern_pkg::Matrix[0][1] == 4'hB &&
        pattern_pkg::Fill == 12'hCCC && pattern_pkg::Bits == 4'hA);
    c_pattern: cover property (@(posedge clk) idx == 2'd3 && result == 4'h3);
endmodule
"""
    project = project_from(workspace, "packed_pattern_probe", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v6\n")
    proof = workspace / "proof"
    result = claim("dev-prove-events", project, "--property", "p_pattern", "--output-dir", proof,
                   cwd=workspace)
    assert result["status"] == "PROVEN", result
    checked = claim("dev-verify-event-proof", project, "--property", "p_pattern", "--evidence-dir", proof,
                    cwd=workspace)
    assert checked["status"] == "PROOF_REVALIDATED"
    for kind in ("initiation", "consecution", "safety"):
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
            "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
            cwd=workspace, executable=CHECKER)
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "c_pattern", "--output-dir", witness,
                 "--frames", "2", cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_pattern", "--evidence-dir", witness,
                 cwd=workspace)["status"] == "REVALIDATED"
    for pattern, diagnostic in (
        ("'{First, 4'h2, 4'h8}", "array pattern requires one positional value per element"),
        ("'{first: First, default: 4'h0}", "constant expression references unresolved name 'first'"),
    ):
        (workspace / "packed_pattern_probe.sv").write_text(
            source.replace("'{First, 4'h2, 4'h8, 4'h3}", pattern), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_pattern",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def large_constant_array_lookup(cwd):
    workspace = cwd / "large-constant-array-lookup"
    workspace.mkdir()
    values = ", ".join(["128'hA6"] + ["128'h5C"] * 38 + ["128'hE9"])
    source = """
module large_lookup_probe(input logic clk, input logic signed [6:0] idx,
    output logic [7:0] low, reversed, fixed);
    localparam logic [127:0] Table [-4:35] = '{ENTRIES};
    localparam logic [127:0] Alias [35:-4] = Table;
    localparam logic [127:0] Default [0:39] = '{default: 128'h17};
    localparam logic [7:0] Edge = Table[-4][7:0];
    assign low = Table[idx][7:0];
    assign reversed = Alias[idx][7:0];
    assign fixed = Default[39][7:0];
    logic anchor;
    always_ff @(posedge clk) begin anchor <= low[0]; end
    p_lookup: assert property (@(posedge clk) (idx >= -7'sd4 && idx <= 7'sd35) |->
        low == (idx == -7'sd4 ? 8'hA6 : idx == 7'sd35 ? 8'hE9 : 8'h5C) &&
        reversed == (idx == -7'sd4 ? 8'hE9 : idx == 7'sd35 ? 8'hA6 : 8'h5C) &&
        Edge == 8'hA6 && fixed == 8'h17);
    c_lookup: cover property (@(posedge clk) idx == -7'sd4 && low == 8'hA6 && reversed == 8'hE9);
    c_invalid_zero: cover property (@(posedge clk) idx == 7'sd36 && low == 8'h00);
    c_invalid_one: cover property (@(posedge clk) idx == 7'sd36 && low == 8'hFF);
endmodule
""".replace("ENTRIES", values)
    project = project_from(workspace, "large_lookup_probe", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v6\n")
    proof = workspace / "proof"
    result = claim("dev-prove-events", project, "--property", "p_lookup", "--output-dir", proof,
                   cwd=workspace)
    assert result["status"] == "PROVEN", result
    checked = claim("dev-verify-event-proof", project, "--property", "p_lookup", "--evidence-dir", proof,
                    cwd=workspace)
    assert checked["status"] == "PROOF_REVALIDATED"
    for kind in ("initiation", "consecution", "safety"):
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
            "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
            cwd=workspace, executable=CHECKER)
    for name in ("c_lookup", "c_invalid_zero", "c_invalid_one"):
        witness = workspace / name
        assert claim("dev-check-events", project, "--property", name, "--output-dir", witness,
                     "--frames", "2", cwd=workspace)["status"] == "COVERED"
        assert claim("dev-verify-events", project, "--property", name, "--evidence-dir", witness,
                     cwd=workspace)["status"] == "REVALIDATED"
    for original, replacement, diagnostic in (
        ("Default [0:39]", "Default [0:1024]", "exceeds 1024 elements"),
        ("assign fixed = Default[39][7:0]", "assign fixed = Default[7:0]", "requires a single element index"),
    ):
        (workspace / "large_lookup_probe.sv").write_text(
            source.replace(original, replacement), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_lookup",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def level_sensitive_storage(cwd):
    workspace = cwd / "level-sensitive-storage"
    workspace.mkdir()
    source = """
module latch_child(input logic gate, input logic [1:0] d, output logic [1:0] q);
    if (1) begin : g
        always_latch if (gate) q = d;
    end
endmodule

module latch_probe(input logic clk, gate, input logic [1:0] d, output logic [1:0] q);
    latch_child dut(.gate(gate), .d(d), .q(q));
    logic anchor;
    always_ff @(posedge clk) begin anchor <= q[0]; end
    p_open: assert property (@(posedge clk) gate |-> q == d);
    c_hold: cover property (@(posedge clk) (gate && d == 2'b10 && q == 2'b10)
        ##1 (!gate && d == 2'b01 && q == 2'b10));
    c_wrong_hold: cover property (@(posedge clk) (gate && d == 2'b10 && q == 2'b10)
        ##1 (!gate && d == 2'b01 && q != 2'b10));
endmodule
"""
    project = project_from(workspace, "latch_probe", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v6\n")
    proof = workspace / "proof"
    result = claim("dev-prove-events", project, "--property", "p_open", "--output-dir", proof,
                   cwd=workspace)
    assert result["status"] == "PROVEN", result
    checked = claim("dev-verify-event-proof", project, "--property", "p_open", "--evidence-dir", proof,
                    cwd=workspace)
    assert checked["status"] == "PROOF_REVALIDATED"
    for kind in ("initiation", "consecution", "safety"):
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
            "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
            cwd=workspace, executable=CHECKER)
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "c_hold", "--output-dir", witness,
                 "--frames", "1", cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_hold", "--evidence-dir", witness,
                 cwd=workspace)["status"] == "REVALIDATED"
    assert claim("dev-check-events", project, "--property", "c_wrong_hold", "--output-dir",
                 workspace / "wrong", "--frames", "1", cwd=workspace, code=1)["status"] == "BOUNDED_INCOMPLETE"
    rtl = workspace / "latch_probe.sv"
    rtl.write_text(source.replace("if (gate) q = d;", "if (gate) q <= d;"), encoding="utf-8")
    nba_proof = workspace / "nba-proof"
    assert claim("dev-prove-events", project, "--property", "p_open", "--output-dir", nba_proof,
                 cwd=workspace)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_open", "--evidence-dir", nba_proof,
                 cwd=workspace)["status"] == "PROOF_REVALIDATED"
    nba_witness = workspace / "nba-witness"
    assert claim("dev-check-events", project, "--property", "c_hold", "--output-dir", nba_witness,
                 "--frames", "1", cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_hold", "--evidence-dir", nba_witness,
                 cwd=workspace)["status"] == "REVALIDATED"
    for original, replacement, diagnostic in (
        ("if (gate) q = d;", "if (gate) q = ~q;", "combinational dependency cycle"),
        (".gate(gate)", ".gate(clk)", "delta-cycle model"),
    ):
        (workspace / "latch_probe.sv").write_text(source.replace(original, replacement), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_open",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def indexed_level_sensitive_storage(cwd):
    workspace = cwd / "indexed-level-sensitive-storage"
    workspace.mkdir()
    source = """
module latch_bank(input logic clk, input logic [3:1] gate, input logic [3:1][3:0] d,
                  input logic [1:0] idx, output logic [3:0] read_data);
    logic [3:0] mem[4];
    assign mem[0] = 4'h0;
    for (genvar i = 1; i < 4; i++) begin : g_rf_latches
        always_latch begin
            if (gate[i]) mem[i] = d[i];
        end
    end
    assign read_data = mem[idx];
    logic anchor;
    always_ff @(posedge clk) anchor <= read_data[0];

    p_open: assert property (@(posedge clk)
        mem[0] == 4'h0 && (!gate[1] || mem[1] == d[1]) &&
        (!gate[2] || mem[2] == d[2]) && (!gate[3] || mem[3] == d[3]) &&
        read_data == (idx == 0 ? 4'h0 : idx == 1 ? mem[1] : idx == 2 ? mem[2] : mem[3]));
    c_hold: cover property (@(posedge clk)
        (gate == 3'b001 && d[1] == 4'hA)
        ##1 (gate == 3'b010 && d[1] == 4'h5 && d[2] == 4'h7 &&
             mem[1] == 4'hA && mem[2] == 4'h7));
    c_wrong: cover property (@(posedge clk)
        (gate == 3'b001 && d[1] == 4'hA)
        ##1 (gate == 3'b010 && d[1] == 4'h5 && d[2] == 4'h7 &&
             (mem[1] != 4'hA || mem[2] != 4'h7)));
endmodule
"""
    project = project_from(workspace, "latch_bank", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v6\n")
    proof = workspace / "proof"
    result = claim("dev-prove-events", project, "--property", "p_open", "--output-dir", proof,
                   cwd=workspace)
    assert result["status"] == "PROVEN", result
    checked = claim("dev-verify-event-proof", project, "--property", "p_open", "--evidence-dir", proof,
                    cwd=workspace)
    assert checked["status"] == "PROOF_REVALIDATED"
    for kind in ("initiation", "consecution", "safety"):
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
            "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
            cwd=workspace, executable=CHECKER)
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "c_hold", "--output-dir", witness,
                 "--frames", "1", cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_hold", "--evidence-dir", witness,
                 cwd=workspace)["status"] == "REVALIDATED"
    assert claim("dev-check-events", project, "--property", "c_wrong", "--output-dir",
                 workspace / "wrong", "--frames", "1", cwd=workspace, code=1)["status"] == "BOUNDED_INCOMPLETE"
    for original, replacement, diagnostic in (
        ("mem[i] = d[i]", "mem[idx] = d[i]", "supported constant expressions"),
        ("mem[i] = d[i]", "mem[1] = d[i]", "multiple drivers drive packed bit offset"),
        ("assign mem[0] = 4'h0", "assign mem[1] = 4'h0", "multiple"),
    ):
        (workspace / "latch_bank.sv").write_text(source.replace(original, replacement), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_open",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def derived_gated_clock(cwd):
    workspace = cwd / "derived-gated-clock"
    workspace.mkdir()
    source = """
module gated_child(input logic clk, en, d, output logic q, held_data);
    logic en_held, gated;
    always_latch if (!clk) en_held = en;
    assign gated = clk & en_held;
    always_ff @(posedge gated) q <= d;
    always_latch if (gated) held_data = q;
endmodule

module gated_probe(input logic clk, en, d);
    logic q, held_data;
    gated_child dut(.clk(clk), .en(en), .d(d), .q(q), .held_data(held_data));
    p_captured: assert property (@(posedge clk) (q != $past(q)) |-> held_data == q);
    c_captured: cover property (@(posedge clk)
        (!q && d) ##1 (q && held_data));
endmodule
"""
    project = project_from(workspace, "gated_probe", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v6\n")
    proof = workspace / "proof"
    found = claim("dev-prove-events", project, "--property", "p_captured", "--output-dir", proof,
                  cwd=workspace)
    assert found["status"] == "PROVEN", found
    checked = claim("dev-verify-event-proof", project, "--property", "p_captured", "--evidence-dir", proof,
                    cwd=workspace)
    assert checked["status"] == "PROOF_REVALIDATED"
    for kind in ("initiation", "consecution", "safety"):
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
            "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
            cwd=workspace, executable=CHECKER)
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "c_captured", "--output-dir", witness,
                 "--frames", "5", cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_captured", "--evidence-dir", witness,
                 cwd=workspace)["status"] == "REVALIDATED"

    for before, after, diagnostic in (
        ("clk & en_held", "clk & en", "derived clock must be a one-bit input"),
        ("en_held = en", "en_held = q", "derived clock must be a one-bit input"),
        ("if (gated) held_data = q", "if (q) held_data = d", "latch guard can change"),
    ):
        (workspace / "gated_probe.sv").write_text(source.replace(before, after), encoding="utf-8")
        invalid = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_captured",
                                  "--output-dir", workspace / "invalid"], cwd=workspace,
                                 capture_output=True, encoding="utf-8", timeout=60)
        assert invalid.returncode == 2 and diagnostic in invalid.stderr, invalid.stderr


def generated_packed_driver_dependencies(cwd):
    workspace = cwd / "packed-driver-dependencies"
    workspace.mkdir()
    source = """
module packed_dependencies(input logic clk, input logic [3:0] bits);
    logic [6:0] tree;
    logic [1:0] flags;
    for (genvar n = 0; n < 4; n++) begin : leaf
        assign tree[n+3] = bits[n];
    end : leaf
    assign tree[2] = tree[6] | tree[5];
    assign tree[1] = tree[4] | tree[3];
    assign tree[0] = flags[0] | tree[1];
    assign flags[0] = tree[2];
    assign flags[1] = tree[0];
    logic anchor;
    always_ff @(posedge clk) anchor <= flags[1];
    p_tree: assert property (@(posedge clk)
        flags == {(|bits), (bits[3] | bits[2])});
    c_tree: cover property (@(posedge clk) bits == 4'b0010 && flags == 2'b10);
endmodule
"""
    project = project_from(workspace, "packed_dependencies", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v6\n")
    proof = workspace / "proof"
    assert claim("dev-prove-events", project, "--property", "p_tree", "--output-dir", proof,
                 cwd=workspace)["status"] == "PROVEN"
    checked = claim("dev-verify-event-proof", project, "--property", "p_tree", "--evidence-dir", proof,
                    cwd=workspace)
    assert checked["status"] == "PROOF_REVALIDATED"
    for kind in ("initiation", "consecution", "safety"):
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
            "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
            cwd=workspace, executable=CHECKER)
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "c_tree", "--output-dir", witness,
                 "--frames", "2", cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_tree", "--evidence-dir", witness,
                 cwd=workspace)["status"] == "REVALIDATED"
    (workspace / "packed_dependencies.sv").write_text(
        source.replace("flags[0] = tree[2]", "flags[0] = tree[0]"), encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_tree",
                               "--output-dir", workspace / "invalid"], cwd=workspace,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "combinational dependency cycle" in rejected.stderr, rejected.stderr


def conditional_macro_replacement(cwd):
    workspace = cwd / "conditional-macro-replacement"
    workspace.mkdir()
    source = r"""
`define SELECT(flag, unused) \
    `ifdef flag \
        `ifndef NEVER \
            4'hA \
        `else \
            unused \
        `endif \
    `elsif FALLBACK \
        4'h5 \
    `else \
        unused \
    `endif
`define OBJECT \
    // A continued comment remains in the same definition \
    `ifdef FEATURE \
        4'h3 \
    `else \
        `UNDEFINED \
    `endif
`include "locations.svh"
`define FEATURE
`define FALLBACK
module conditional_macro_probe(input logic clk);
    logic anchor;
    localparam int Limit = 4;
    if (Limit < 4) $fatal(2, "Limit too small", Limit);
    localparam int report_line = `SOURCE_LINE;
    localparam report_file = `SOURCE_FILE;
    logic [3:0] first, second, third;
    assign first = `SELECT(FEATURE, `UNDEFINED);
    assign second = `SELECT(ABSENT, `UNDEFINED);
    assign third = `OBJECT;
    always_ff @(posedge clk) anchor <= first[0];
    p_macro: assert property (@(posedge clk) first == 4'hA && second == 4'h5 && third == 4'h3);
endmodule
"""
    (workspace / "locations.svh").write_text(
        "`define SOURCE_LINE `__LINE__\n`define SOURCE_FILE `__FILE__\n", encoding="utf-8")
    project = project_from(workspace, "conditional_macro_probe", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v6\n")
    preprocessed = claim("--preprocess-project", project, cwd=workspace)["units"][0]
    for identifier, expected in (
        ("report_line", str(next(n for n, line in enumerate(source.splitlines(), 1) if "report_line" in line))),
        ("report_file", json.dumps(preprocessed["path"])),
    ):
        tokens = preprocessed["tokens"]
        index = next(i for i, token in enumerate(tokens) if token["text"] == identifier)
        assert tokens[index + 2]["text"] == expected, tokens[index:index + 4]
    proof = workspace / "proof"
    found = claim("dev-prove-events", project, "--property", "p_macro", "--output-dir", proof,
                  cwd=workspace)
    assert found["status"] == "PROVEN", found
    checked = claim("dev-verify-event-proof", project, "--property", "p_macro", "--evidence-dir", proof,
                    cwd=workspace)
    assert checked["status"] == "PROOF_REVALIDATED"
    for kind in ("initiation", "consecution", "safety"):
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
            "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
            cwd=workspace, executable=CHECKER)
    for before, after, diagnostic in (
        ("Limit = 4", "Limit = 3", 'active elaboration $fatal: "Limit too small"'),
        ('$fatal(2, "Limit too small"', '$fatal(9, "Limit too small"', "literal finish code"),
        ("`define FEATURE", "`define __LINE__ 0", "cannot redefine source-location directive"),
        ("`ifdef flag", "`ifdef flag surplus", "unexpected directive arguments: ifdef"),
        ("`define FALLBACK", "// No fallback", "undefined macro: UNDEFINED"),
        ("`define FEATURE", "`define NEVER\n`define FEATURE", "undefined macro: UNDEFINED"),
        ("4'h3 \\\n", "4'h3 \\\n    `else \\\n    `else \\\n", "directive follows else"),
    ):
        (workspace / "conditional_macro_probe.sv").write_text(
            source.replace(before, after), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_macro",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def asynchronous_sva_disable(cwd):
    workspace = cwd / "asynchronous-sva-disable"
    workspace.mkdir()
    source = """
module disable_child(input logic clk, reset, request);
    logic reset_since_sample;
    always_ff @(posedge clk or posedge reset) begin
        if (reset) reset_since_sample <= 1'b1;
        else reset_since_sample <= 1'b0;
    end
    property pending;
        @(posedge clk) disable iff (reset !== '0)
            ((request |=> !reset_since_sample));
    endproperty
    p_pending: assert property (pending);
    c_interrupted: cover property (@(posedge clk)
        (!reset && request) ##1 (!reset && reset_since_sample));
    c_cancelled: cover property (@(posedge clk) disable iff (reset)
        (!reset && request) ##1 (!reset && reset_since_sample));
    p_current: assert property (@(posedge clk) disable iff (clk) 1'b0)
        else begin $error("clock must disable this attempt at %0t", $time); end
    c_disabled: cover property (@(posedge clk) disable iff (clk) 1'b1);
endmodule

module disable_probe(input logic clk, reset, request);
    disable_child dut(.clk(clk), .reset(reset), .request(request));
endmodule
"""
    project = project_from(workspace, "disable_probe", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v6\n")
    for name, expected in (("dut.p_pending", "PROVEN"), ("dut.p_current", "PROVEN"),
                           ("dut.c_cancelled", "UNREACHABLE")):
        proof = workspace / name
        result = claim("dev-prove-events", project, "--property", name, "--output-dir", proof,
                       cwd=workspace)
        assert result["status"] == expected, result
        checked = claim("dev-verify-event-proof", project, "--property", name, "--evidence-dir", proof,
                        cwd=workspace)
        assert checked["status"] == "PROOF_REVALIDATED"
        for kind in ("initiation", "consecution", "safety"):
            assert "Q3A_PROOF_CHECK ACCEPTED" in run(
                "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
                "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
                cwd=workspace, executable=CHECKER)
    witness = workspace / "witness"
    result = claim("dev-check-events", project, "--property", "dut.c_interrupted", "--output-dir",
                   witness, "--frames", "6", cwd=workspace)
    assert result["status"] == "COVERED", result
    assert claim("dev-verify-events", project, "--property", "dut.c_interrupted", "--evidence-dir",
                 witness, cwd=workspace)["status"] == "REVALIDATED"
    assert claim("dev-check-events", project, "--property", "dut.c_disabled", "--output-dir",
                 workspace / "disabled", "--frames", "3", cwd=workspace,
                 code=1)["status"] == "BOUNDED_COMPLETE"
    (workspace / "disable_probe.sv").write_text(
        source.replace("disable iff (reset !== '0)", ""), encoding="utf-8")
    result = claim("dev-check-events", project, "--property", "dut.p_pending", "--output-dir",
                   workspace / "no-abort", "--frames", "6", cwd=workspace)
    assert result["status"] == "FAIL", result

    (workspace / "disable_probe.sv").write_text(
        source.replace("disable iff (clk) 1'b0", "disable iff (reset_since_sample) 1'b0"),
        encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "dut.p_current",
                               "--output-dir", workspace / "invalid"], cwd=workspace,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "requires post-update scheduling" in rejected.stderr, rejected.stderr


def generated_sva_checks(cwd):
    workspace = cwd / "generated-sva-checks"
    workspace.mkdir()
    source = """
module generated_sva_child(input logic clk, reset, input logic [1:0] data);
    for (genvar i = 0; i < 2; ++i) begin : g_lane
        localparam int Lane = i;
        logic local_value;
        assign local_value = data[Lane];
        p_bit: assert property (@(posedge clk) disable iff (reset)
            local_value == data[i] && $past(local_value) == $past(data[i]));
        c_bit: cover property (@(posedge clk) !reset && local_value && data == 2'b10);
    end
    if (0) begin : g_inactive
        p_bit: assert property (@(posedge clk) 1'b0);
    end
endmodule

module generated_sva_probe(input logic clk, reset, input logic [1:0] data);
    generated_sva_child dut(.clk(clk), .reset(reset), .data(data));
endmodule
"""
    project = project_from(workspace, "generated_sva_probe", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v6\n")
    for lane in range(2):
        name = f"dut.g_lane[{lane}].p_bit"
        proof = workspace / f"proof-{lane}"
        found = claim("dev-prove-events", project, "--property", name, "--output-dir", proof,
                      cwd=workspace)
        assert found["status"] == "PROVEN", found
        checked = claim("dev-verify-event-proof", project, "--property", name, "--evidence-dir",
                        proof, cwd=workspace)
        assert checked["status"] == "PROOF_REVALIDATED"
        for kind in ("initiation", "consecution", "safety"):
            assert "Q3A_PROOF_CHECK ACCEPTED" in run(
                "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
                "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
                cwd=workspace, executable=CHECKER)
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "dut.g_lane[1].c_bit",
                 "--output-dir", witness, "--frames", "1", cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "dut.g_lane[1].c_bit",
                 "--evidence-dir", witness, cwd=workspace)["status"] == "REVALIDATED"
    assert claim("dev-check-events", project, "--property", "dut.g_lane[0].c_bit",
                 "--output-dir", workspace / "other-lane", "--frames", "1", cwd=workspace,
                 code=1)["status"] == "BOUNDED_COMPLETE"
    rejected = subprocess.run(
        [SOURCE, "dev-prove-events", project, "--property", "dut.g_inactive.p_bit",
         "--output-dir", workspace / "invalid"], cwd=workspace, capture_output=True,
        encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "unknown event assertion or cover 'dut.g_inactive.p_bit'" in rejected.stderr, rejected.stderr


def static_startup_assertions(cwd):
    workspace = cwd / "static-startup-assertions"
    workspace.mkdir()
    source = """
module startup_probe(input logic clk, runtime_ok, output logic enabled);
    localparam bit SkipConnectivity = 1;
    wire tied = runtime_ok || 1'b1;
    initial begin
        #1ps;
        Const_A: assert (1'b1 === 1'b1);
    end
    initial begin
        #2;
        StaticGuard_A: assert (runtime_ok === 1'b1 || SkipConnectivity)
            else begin $error("connectivity"); end
    end
    for (genvar i = 0; i < 2; ++i) begin : checks
        initial assert (i < 2);
    end
    if (0) begin : inactive
        initial begin
            #1ps;
            Inactive_A: assert (1'b0);
        end
    end
    assign enabled = runtime_ok;
    p_enabled: assert property (@(posedge clk) enabled == runtime_ok);
endmodule
"""
    project = project_from(workspace, "startup_probe", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v6\n")
    proof = workspace / "proof"
    assert claim("dev-prove-events", project, "--property", "p_enabled", "--output-dir", proof,
                 cwd=workspace)["status"] == "PROVEN"
    checked = claim("dev-verify-event-proof", project, "--property", "p_enabled", "--evidence-dir", proof,
                    cwd=workspace)
    assert checked["status"] == "PROOF_REVALIDATED"
    for kind in ("initiation", "consecution", "safety"):
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
            "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
            cwd=workspace, executable=CHECKER)
    for before, after, diagnostic in (
        ("1'b1 === 1'b1", "1'b1 === 1'b0", "Const_A' is statically false"),
        ("#1ps;\n        Const_A: assert (1'b1 === 1'b1);",
         "Const_A: assert (tied === 1'b1);", "Const_A' depends on runtime values"),
        ("SkipConnectivity = 1", "SkipConnectivity = 0", "requires simulation-time scheduling"),
        ("if (0)", "if (1)", "inactive.Inactive_A' is statically false"),
        ("#2;", "#runtime_ok;", "startup assertion delay must be a decimal integer"),
        ("#1ps;", "#1 ps;", "expected 'assert'"),
    ):
        (workspace / "startup_probe.sv").write_text(source.replace(before, after), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_enabled",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def named_startup_programs(cwd):
    workspace = cwd / "named-startup-programs"
    workspace.mkdir()
    source = """
module startup_program(input logic clk, input logic data_i, output logic data_o);
    localparam int Order [4] = '{2, 0, 3, 1};
    localparam logic [69:0] TopBit = 70'h200000000000000000;
    localparam logic [7:0] OneBitResult = &4'hf;
    if (!(|TopBit) || (^TopBit) != 1 || (~^TopBit) != 0 || (^~TopBit) != 0 ||
        (~&4'hf) != 0 || (~|4'h0) != 1 || OneBitResult != 8'd1)
        $fatal(1, "invalid constant reduction");
    localparam int OrderWidth = 16;
    if (2**$clog2(OrderWidth) != OrderWidth)
        $fatal(1, "order width must be a power of two");
    if (1) begin : generated
        logic [3:0] startup_mask;
        initial begin : check_order
            logic [3:0] local_mask;
            local_mask = '0;
            startup_mask = '0;
            for (int i = 0; i < 4; i++) begin
                startup_mask[Order[i]] = 1'b1;
                local_mask[i] = 1'b1;
            end
            Permutation_A: assert (&startup_mask && local_mask == 4'hf)
                else begin $error("invalid permutation"); end
        end : check_order
        assign data_o = data_i;
    end
    if (0) begin : inactive
        initial begin : skipped
            data_o = 1'b0;
            assert (1'b0);
        end
    end
    function automatic logic matches(input logic lhs, input logic rhs);
        if (&4'hf) return lhs == rhs;
        else $error("unselected diagnostic");
    endfunction
    Visible_A: assert property (@(posedge clk) matches(data_o, data_i));
    Data_C: cover property (@(posedge clk) data_o);
endmodule
"""
    project = project_from(workspace, "startup_program", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v6\n")
    evidence = workspace / "proof"
    assert claim("dev-prove-events", project, "--property", "Visible_A", "--output-dir", evidence,
                 cwd=workspace)["status"] == "PROVEN"
    checked = claim("dev-verify-event-proof", project, "--property", "Visible_A", "--evidence-dir", evidence,
                    cwd=workspace)
    assert checked["status"] == "PROOF_REVALIDATED"
    for kind in ("initiation", "consecution", "safety"):
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", evidence / (kind + ".cnf"), evidence / (kind + ".q3adrat"),
            "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
            cwd=workspace, executable=CHECKER)
    witness = workspace / "cover"
    assert claim("dev-check-events", project, "--property", "Data_C", "--output-dir", witness,
                 "--frames", "1", cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "Data_C", "--evidence-dir", witness,
                 cwd=workspace)["status"] == "REVALIDATED"
    for before, after, diagnostic in (
        ("'{2, 0, 3, 1}", "'{2, 0, 3, 0}", "Permutation_A' is statically false"),
        ("70'h200000000000000000", "70'h0", "invalid constant reduction"),
        ("if (&4'hf)", "if (&4'h0)", "unsupported task call '$error'"),
        ("assign data_o = data_i;", "assign data_o = startup_mask[0];", "referenced outside its startup block"),
        ("if (0)", "if (1)", "must be a generate-local scratch variable"),
        ("startup_mask = '0;", "startup_mask = startup_mask;", "read before"),
        ("local_mask == 4'hf", "data_i", "requires simulation-time scheduling"),
        ("startup_mask[Order[i]] = 1'b1;", "startup_mask[Order[i]] <= 1'b1;", "must use blocking"),
    ):
        (workspace / "startup_program.sv").write_text(source.replace(before, after), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "Visible_A",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


    four_state_path = workspace / "startup_program.sv"
    four_state_source = source.replace("return lhs == rhs;", "return lhs === rhs;")
    project.write_text(project.read_text(encoding="utf-8").replace(
        "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\noption event_cnf compact-v6\n",
        "option profile Q3A-FOUR-STATE-DEVELOPMENT\n"), encoding="utf-8")
    four_state_path.write_text(four_state_source, encoding="utf-8")
    proof = workspace / "four-state-proof"
    args = (project, "--property", "Visible_A", "--evidence-dir", proof, "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "REVALIDATED"
    assert "Q3A_PROOF_CHECK ACCEPTED" in run(
        "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
        "--model-sha256", checked["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
        cwd=workspace, executable=CHECKER)
    for before, after, diagnostic in (
        ("'{2, 0, 3, 1}", "'{2, 0, 3, 0}", "Permutation_A' is statically false"),
        ("local_mask == 4'hf", "data_i", "simulation-time scheduling"),
        ("assign data_o = data_i;", "assign data_o = startup_mask[0];", "referenced outside its startup block"),
        ("initial begin : check_order", "initial begin : check_order #1;", "require zero delay"),
        ("startup_mask = '0;", "startup_mask = startup_mask;", "read before"),
        ("OrderWidth = 16", "OrderWidth = 12", "order width must be a power of two"),
        ("assign data_o = data_i;", "assign data_o = data_i ** 2;", "operator '**' is outside"),
    ):
        four_state_path.write_text(four_state_source.replace(before, after), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-four-state", project, "--property", "Visible_A",
                                   "--evidence-dir", workspace / "invalid-four-state", "--steps", "1"],
                                  cwd=workspace, capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def event_aligned_select_in_combinational_array(cwd):
    root = cwd / "event-aligned-select-array"
    root.mkdir()
    project = project_from(root, "select_array", """
module select_array(input logic clk, input logic signed [7:0] idx,
                    input logic [(65536*65536)+8*64-1:65536*65536] data, output logic [7:0] q);
    logic [7:0] stages [63:0];
    always_comb begin
        for (int i = 0; i < 64; i++) stages[i] = data[8*idx +: 8];
    end
    always_ff @(posedge clk) q <= stages[63];
    p_valid: assert property (@(posedge clk) (idx >= 0 && idx < 64) |=>
        q == 8'($past(data) >> (8*$past(idx))));
    c_outside: cover property (@(posedge clk) idx == -1 ##1 q == 8'ha5);
    c_unrelated: cover property (@(posedge clk) idx == -1);
endmodule
""")
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")

    clean = claim("dev-check-events", project, "--property", "p_valid", "--frames", "4",
                  "--output-dir", root / "clean", cwd=root, code=1)
    assert clean["bounded_status"] == "BOUNDED_PASS", clean
    assert clean["status"] == "BOUNDED_INCOMPLETE" and clean["stop_detail"]["reason"] == "pending_boundary", clean
    witness = root / "outside"
    assert claim("dev-check-events", project, "--property", "c_outside", "--frames", "4",
                 "--output-dir", witness, cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_outside", "--evidence-dir", witness,
                 cwd=root)["status"] == "REVALIDATED"
    manifest = project.read_text(encoding="utf-8")
    project.write_text(manifest + "option loop_expansion_nodes 1\n", encoding="utf-8")
    capped = claim("dev-check-events", project, "--property", "p_valid", "--frames", "4",
                   "--output-dir", root / "capped", cwd=root, code=2)
    diagnostic, = capped["diagnostics"]
    assert diagnostic["code"] == "Q3A_LOWERING_ERROR" and "in the property cone" in diagnostic["message"], capped
    unrelated = root / "unrelated"
    assert claim("dev-check-events", project, "--property", "c_unrelated", "--frames", "1",
                 "--output-dir", unrelated, cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_unrelated", "--evidence-dir", unrelated,
                 cwd=root)["status"] == "REVALIDATED"
    source_path = root / "select_array.sv"
    source = source_path.read_text(encoding="utf-8")
    source_path.write_text(source.replace("endmodule", "a_dep: assume property (@(posedge clk) q == 0);\nendmodule"),
                           encoding="utf-8")
    assumed = claim("dev-check-events", project, "--property", "c_unrelated", "--frames", "1",
                    "--output-dir", root / "assumed", cwd=root, code=2)
    assert "in the property cone" in assumed["diagnostics"][0]["message"], assumed
    source_path.write_text(source, encoding="utf-8")
    project.write_text(manifest + "option loop_expansion_nodes 131072\n", encoding="utf-8")
    enlarged = claim("dev-check-events", project, "--property", "p_valid", "--frames", "4",
                     "--output-dir", root / "enlarged", cwd=root, code=1)
    assert enlarged["bounded_status"] == "BOUNDED_PASS", enlarged
    project.write_text(manifest, encoding="utf-8")
    (root / "select_array.sv").write_text("module select_array(input logic clk; endmodule\n", encoding="utf-8")
    rejected = claim("dev-check-events", project, "--property", "p_valid", "--frames", "4",
                     "--output-dir", root / "bad", cwd=root, code=2)
    diagnostic, = rejected["diagnostics"]
    assert diagnostic["code"] == "Q3A_PARSE_ERROR" and diagnostic["location"]["line"] == 1, rejected

    hierarchy = root / "hierarchy"
    hierarchy.mkdir()
    nested = project_from(hierarchy, "select_top", """
module select_leaf(input logic [511:0] data, input logic [7:0] idx, output logic [7:0] value);
    logic [7:0] stages [63:0];
    always_comb begin
        for (int i = 0; i < 64; i++) stages[i] = data[8*idx +: 8];
        value = stages[63];
    end
endmodule
module select_mid(input logic [511:0] data, input logic [7:0] idx, output logic [7:0] value);
    select_leaf leaf(.data(data), .idx(idx), .value(value));
endmodule
module select_top(input logic clk, input logic [511:0] data, input logic [7:0] idx, output logic [7:0] q);
    wire [7:0] selected;
    select_mid mid(.data(data), .idx(idx), .value(selected));
    always_ff @(posedge clk) q <= selected;
    c_dependent: cover property (@(posedge clk) idx == 1 ##1 q == 8'ha5);
    c_unrelated: cover property (@(posedge clk) idx == 1);
endmodule
""")
    with nested.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option loop_expansion_nodes 1\n")
    dependent = claim("dev-check-events", nested, "--property", "c_dependent", "--frames", "2",
                      "--output-dir", hierarchy / "dependent", cwd=hierarchy, code=2)
    assert "in the property cone" in dependent["diagnostics"][0]["message"], dependent
    nested_witness = hierarchy / "unrelated"
    assert claim("dev-check-events", nested, "--property", "c_unrelated", "--frames", "2",
                 "--output-dir", nested_witness, cwd=hierarchy)["status"] == "COVERED"
    assert claim("dev-verify-events", nested, "--property", "c_unrelated", "--evidence-dir", nested_witness,
                 cwd=hierarchy)["status"] == "REVALIDATED"


def fixed_array_queries(cwd):
    workspace = cwd / "fixed-array-queries"
    workspace.mkdir()
    source = """
package probe_pkg;
    localparam logic [2:5] Table [-2:1] = '{default: 4'd3};
    localparam int Base = $low(Table);
    localparam int Length = $size(Table);
endpackage
module query_sink(input logic signed [31:0] bound, output logic valid);
    assign valid = bound == -3;
endmodule
module query_probe(input logic clk, input logic choose, input logic [-3:1] word,
    output logic valid, output logic [3:0] lane);
    localparam logic [7:4] Mask [4:2] = '{default: 4'd5};
    localparam int PackedLength = $size(probe_pkg::Table, 1 + 1);
    query_sink sink(.bound($low(word)), .valid(valid));
    if (probe_pkg::Base != -2 || probe_pkg::Length != 4 || PackedLength != 4)
        $fatal(1, "wrong package array shape");
    if ($high(Mask) != 4 || $low(Mask) != 2 || $increment(Mask) != 1 ||
        $left(Mask, 2) != 7 || $right(Mask, 2) != 4)
        $fatal(1, "wrong descending array bounds");
    initial begin
        #1ps;
        Bounds_A: assert ($increment(word) == -1 && $size(word) == 5);
    end
    assign lane = choose ? Mask[$right(Mask)] : probe_pkg::Table[$high(probe_pkg::Table)];
    Check_A: assert property (@(posedge clk) valid && lane == (choose ? 4'd5 : 4'd3));
    Select_C: cover property (@(posedge clk) choose && lane == 4'd5);
endmodule
"""
    project = project_from(workspace, "query_probe", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v6\n")
    proof = workspace / "proof"
    assert claim("dev-prove-events", project, "--property", "Check_A", "--output-dir", proof,
                 cwd=workspace)["status"] == "PROVEN"
    checked = claim("dev-verify-event-proof", project, "--property", "Check_A", "--evidence-dir", proof,
                    cwd=workspace)
    assert checked["status"] == "PROOF_REVALIDATED"
    for kind in ("initiation", "consecution", "safety"):
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
            "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
            cwd=workspace, executable=CHECKER)
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "Select_C", "--output-dir", witness,
                 "--frames", "2", cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "Select_C", "--evidence-dir", witness,
                 cwd=workspace)["status"] == "REVALIDATED"
    for before, after, diagnostic in (
        ("$left(Mask, 2)", "$left(Mask, 3)", "valid constant dimension"),
        ("$size(word)", "$size(word, choose)", "supported constant expressions"),
        ("$low(word)", "$low(word[-3])", "whole named array or packed vector"),
        ("$high(Mask)", "$high(missing)", "named fixed constant array or vector"),
    ):
        (workspace / "query_probe.sv").write_text(source.replace(before, after), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "Check_A",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def generated_integer_signals(cwd):
    workspace = cwd / "generated-integer-signals"
    workspace.mkdir()
    source = """
module integer_consumer(input logic signed [31:0] value, output logic negative);
    assign negative = value < 0;
endmodule
module integers(input logic clk, input logic choose, output logic [1:0] negative);
    int fixture;
    assign fixture = -1;
    for (genvar g = 0; g < 2; ++g) begin : lanes
        integer signed v;
        int unsigned u, offset;
        assign offset = g;
        assign v = choose ? fixture - $signed(offset) : 32'sd1 + $signed(offset);
        assign u = $unsigned(v);
        integer_consumer consume(.value(v), .negative(negative[g]));
        Bounds_A: assert property (@(posedge clk) $low(v) == 0 && $high(v) == 31 &&
            $size(u) == 32 && (v < 0) == choose && (u < 0) == 1'b0 &&
            u == (choose ? 32'hffffffff - g : 32'd1 + g));
        Negative_C: cover property (@(posedge clk) v == -2);
    end
    Sign_A: assert property (@(posedge clk) negative == {choose, choose});
endmodule
"""
    project = project_from(workspace, "integers", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v6\n")
    for property_name in ("Sign_A", "lanes[0].Bounds_A", "lanes[1].Bounds_A"):
        proof = workspace / (property_name + "-proof")
        assert claim("dev-prove-events", project, "--property", property_name, "--output-dir", proof,
                     cwd=workspace)["status"] == "PROVEN"
        checked = claim("dev-verify-event-proof", project, "--property", property_name,
                        "--evidence-dir", proof, cwd=workspace)
        assert checked["status"] == "PROOF_REVALIDATED"
        for kind in ("initiation", "consecution", "safety"):
            assert "Q3A_PROOF_CHECK ACCEPTED" in run(
                "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
                "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
                cwd=workspace, executable=CHECKER)
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "lanes[1].Negative_C",
                 "--output-dir", witness, "--frames", "2", cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "lanes[1].Negative_C",
                 "--evidence-dir", witness, cwd=workspace)["status"] == "REVALIDATED"
    for before, after, diagnostic in (
        ("integer signed v;", "integer signed v = 0;", "expected ';'"),
        ("assign fixture = -1;", "assign fixture = v;", "unresolved expression name"),
        ("int unsigned u, offset;", "int unsigned u, v;", "duplicate"),
    ):
        (workspace / "integers.sv").write_text(source.replace(before, after), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "Sign_A",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def leading_sva_delays(cwd):
    workspace = cwd / "leading-sva-delays"
    workspace.mkdir()
    source = """
module leading(input logic clk, input logic [2:0] data, input logic start);
    logic [2:0] previous;
    always_ff @(posedge clk) previous <= data;
    Compare_A: assert property (@(posedge clk) start |-> ##1
        ($stable(data) == (data == previous) &&
         $changed(data) == (data != previous) &&
         $rose(data) == (data[0] && !previous[0]) &&
         $fell(data) == (!data[0] && previous[0])));
    History_C: cover property (@(posedge clk) ##1 ($stable(data) && data == 3'd5));
    Range_C: cover property (@(posedge clk) ##[2:3] (data == 3'd6));
    Zero_C: cover property (@(posedge clk) ##0 (data == 3'd7));
    ReadEarly_A: assert property (@(posedge clk) start |-> ##1 (data == previous));
endmodule
"""
    project = project_from(workspace, "leading", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v6\n")
    proof = workspace / "proof"
    assert claim("dev-prove-events", project, "--property", "Compare_A", "--output-dir", proof,
                 cwd=workspace)["status"] == "PROVEN"
    checked = claim("dev-verify-event-proof", project, "--property", "Compare_A",
                    "--evidence-dir", proof, cwd=workspace)
    assert checked["status"] == "PROOF_REVALIDATED"
    for kind in ("initiation", "consecution", "safety"):
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
            "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
            cwd=workspace, executable=CHECKER)
    for property_name, frames, status in (
        ("Zero_C", 0, "COVERED"),
        ("History_C", 1, "COVERED"),
        ("Range_C", 2, "COVERED"),
        ("ReadEarly_A", 1, "FAIL"),
    ):
        witness = workspace / (property_name + "-witness")
        report = claim("dev-check-events", project, "--property", property_name,
                       "--output-dir", witness, "--frames", str(frames), cwd=workspace)
        assert report["status"] == status, report
        assert claim("dev-verify-events", project, "--property", property_name,
                     "--evidence-dir", witness, cwd=workspace)["status"] == "REVALIDATED"
        if frames:
            early = claim("dev-check-events", project, "--property", property_name,
                          "--output-dir", workspace / (property_name + "-early"),
                          "--frames", str(frames - 1), cwd=workspace, code=1)
            assert early["status"] == "BOUNDED_INCOMPLETE", early
    for before, after, diagnostic in (
        ("##[2:3]", "##[2:$]", "unbounded"),
        ("$stable(data)", "$stable(data, clk)", "alternate clocks"),
    ):
        (workspace / "leading.sv").write_text(source.replace(before, after), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "Compare_A",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def four_state_unknown_detection(cwd):
    workspace = cwd / "four-state-unknown-detection"
    workspace.mkdir()
    x_data = "x" + "0" * 69
    z_data = "z" + "0" * 69
    source = f"""
module known_consumer(input logic value, output logic observed);
    assign observed = value;
endmodule
module unknown_probe(input logic clk, input logic [69:0] data, output logic has_unknown);
    known_consumer observe(.value($isunknown(data)), .observed(has_unknown));
    Exact_A: assert property (@(posedge clk)
        (has_unknown === ((^data) === 1'bx)) &&
        !$isunknown(data & 70'd0) &&
        $isunknown(2'b0x) && $isunknown(2'b0z) && !$isunknown(2'b01));
    Known_C: cover property (@(posedge clk) data === 70'd1 && !has_unknown);
    X_C: cover property (@(posedge clk) data === 70'b{x_data} && has_unknown);
    BadKnown_A: assert property (@(posedge clk) (data === 70'b{z_data}) |-> !has_unknown);
endmodule
"""
    project = project_from(workspace, "unknown_probe", source)
    manifest = project.read_text(encoding="utf-8")
    profile = "option profile Q3A-FOUR-STATE-DEVELOPMENT\n"
    project.write_text(manifest + profile, encoding="utf-8")
    evidence = workspace / "proof"
    args = (project, "--property", "Exact_A", "--evidence-dir", evidence, "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "REVALIDATED"
    assert "Q3A_PROOF_CHECK ACCEPTED" in run(
        "--check-drat", evidence / "query.cnf", evidence / "proof.q3adrat",
        "--model-sha256", checked["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
        cwd=workspace, executable=CHECKER)
    for prop, status, bits in (
        ("Known_C", "COVERED", "0" * 69 + "1"),
        ("X_C", "COVERED", x_data),
        ("BadKnown_A", "COUNTEREXAMPLE", z_data),
    ):
        evidence = workspace / prop
        args = (project, "--property", prop, "--evidence-dir", evidence, "--steps", "1")
        extra = ("--save-witness",) if status == "COUNTEREXAMPLE" else ()
        assert claim("dev-prove-four-state", *args, *extra, cwd=workspace)["status"] == status
        vcd = workspace / (prop + ".vcd")
        replay = claim("dev-verify-four-state", *args, "--vcd", vcd, cwd=workspace)
        assert replay["status"] == status and replay["source_replayed"], replay
        assert f"b{bits} " in vcd.read_text(encoding="utf-8")
    project.write_text(manifest + "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n", encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "Exact_A",
                               "--output-dir", workspace / "invalid"], cwd=workspace,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "$isunknown requires the four-state" in rejected.stderr, rejected.stderr
    project.write_text(manifest + profile, encoding="utf-8")
    (workspace / "unknown_probe.sv").write_text(source.replace("$isunknown(data)", "$isunknown(data, clk)"),
                                              encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-prove-four-state", project, "--property", "Exact_A",
                               "--evidence-dir", workspace / "invalid", "--steps", "1"], cwd=workspace,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "requires exactly one argument" in rejected.stderr, rejected.stderr


def four_state_single_sample_disable(cwd):
    workspace = cwd / "four-state-single-sample-disable"
    workspace.mkdir()
    source = """
module reset_guard(input logic clk, input logic rst_n, input logic signed [2:0] idx,
    input logic [-1:1][3:0] asc, input logic [1:-1][3:0] desc);
    logic reset_alias;
    assign reset_alias = rst_n;
    Simple_A: assert property (@(posedge clk) disable iff (rst_n !== 1'b1)
        (rst_n === 1'b1)) else begin $error("enabled reset"); end
    Reset_M: assume property (@(posedge clk) disable iff (rst_n !== 1'b1) (rst_n === 1'b1));
    Implication_A: assert property (@(posedge clk) disable iff (rst_n !== 1'b1)
        (1'b1 |-> rst_n === 1'b1));
    Enabled_C: cover property (@(posedge clk) disable iff (rst_n !== 1'b1) 1'b1);
    Blocked_C: cover property (@(posedge clk) disable iff (rst_n !== 1'b1) (rst_n === 1'b0));
    Unknown_A: assert property (@(posedge clk) disable iff (rst_n)
        ((rst_n !== 1'bx) && (rst_n !== 1'bz)));
    localparam logic [0:1][3:0] Table = '{4'h8, 4'h1};
    localparam logic [3:0] Flags = '{default: 1'b1};
    function automatic logic [3:0] compare_lanes(input logic [0:1][3:0] lanes);
        logic [0:3] dest;
        for (int i = 0; i < 2; i++) begin
            dest[i*2 +: 2] = lanes[0][3-i*2 -: 2] ^ lanes[1][3-i*2 -: 2];
        end
        return dest;
    endfunction
    Pattern_A: assert property (@(posedge clk)
        (Table[0] === 4'h8) && (Table[1] === 4'h1) && (Flags === 4'hf) &&
        (compare_lanes(Table) === 4'h9));
    localparam logic [167:0] WideLayout [166] = '{default:168'd3};
    if ($high(WideLayout) != 165) begin : check_array_layout
        $fatal(1, "constant table layout mismatch");
    end
    localparam int CastWidth = $size(Table, 2) * 2;
    Cast_A: assert property (@(posedge clk)
        (CastWidth'(4'bzx01) === 8'b0000zx01) &&
        ((CastWidth-0)'($signed(4'bzx01)) === 8'bzzzzzx01) &&
        (2'(4'bz0x1) === 2'bx1) && (5'(32'd33) === 5'd1));
    ArrayBounds_A: assert property (@(posedge clk)
        $low(WideLayout) == 0 && $high(WideLayout) == 165 &&
        $size(WideLayout, 2) == 168 && WideLayout[$high(WideLayout)] === 168'd3);
    function automatic logic [4:0] count_steps(input logic [4:0] remaining);
        logic [4:0] count;
        count = '0;
        for (int i = 0; i < remaining; i++) begin
            remaining = remaining - 1;
            count = 5'(count + 1);
        end
        return count;
    endfunction
    Loop_A: assert property (@(posedge clk)
        (count_steps(5'd5) === 5'd3) && (count_steps(5'd0) === 5'd0));
    logic [3:0] expected_asc, expected_desc;
    logic [11:0] flat_asc, flat_desc;
    assign flat_asc = asc;
    assign flat_desc = desc;
    assign expected_asc = idx === -3'sd1 ? flat_asc[11:8] :
        idx === 3'sd0 ? flat_asc[7:4] : idx === 3'sd1 ? flat_asc[3:0] : 4'bxxxx;
    assign expected_desc = idx === -3'sd1 ? flat_desc[3:0] :
        idx === 3'sd0 ? flat_desc[7:4] : idx === 3'sd1 ? flat_desc[11:8] : 4'bxxxx;
    PackedIndex_A: assert property (@(posedge clk)
        (asc[idx] === expected_asc) && (desc[idx] === expected_desc) &&
        (asc[idx][3:2] === expected_asc[3:2]) && (asc[2] === 4'bxxxx));
endmodule
"""
    project = project_from(workspace, "reset_guard", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    for prop in ("Simple_A", "Implication_A", "Pattern_A", "Cast_A", "ArrayBounds_A", "Loop_A", "PackedIndex_A"):
        evidence = workspace / prop
        args = (project, "--property", prop, "--evidence-dir", evidence, "--steps", "1")
        assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
        checked = claim("dev-verify-four-state", *args, cwd=workspace)
        assert checked["status"] == "REVALIDATED"
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", evidence / "query.cnf", evidence / "proof.q3adrat",
            "--model-sha256", checked["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
            cwd=workspace, executable=CHECKER)
    for prop, status in (("Enabled_C", "COVERED"), ("Unknown_A", "COUNTEREXAMPLE")):
        args = (project, "--property", prop, "--evidence-dir", workspace / prop, "--steps", "1")
        extra = ("--save-witness",) if status == "COUNTEREXAMPLE" else ()
        assert claim("dev-prove-four-state", *args, *extra, cwd=workspace)["status"] == status
        replay = claim("dev-verify-four-state", *args, cwd=workspace)
        assert replay["status"] == status and replay["source_replayed"], replay
    distinct = claim("dev-prove-four-state", project, "--property", "Simple_A", "--evidence-dir",
                     workspace / "distinct", "--steps", "1", "--exit-codes", "distinct",
                     cwd=workspace, code=4)
    assert distinct["status"] == "BOUNDED_PASS" and distinct["exit_code"] == 4, distinct
    blocked = claim("dev-prove-four-state", project, "--property", "Blocked_C",
                    "--evidence-dir", workspace / "blocked", "--steps", "1", cwd=workspace, code=1)
    assert blocked["status"] == "NOT_FOUND_WITHIN_BOUND", blocked
    for before, after, diagnostic in (
        ("|->", "|=>", "must match one modeled binary asynchronous reset"),
        ("disable iff (rst_n)", "disable iff (reset_alias)", "requires primary inputs"),
        ("5'(32'd33)", "0'(32'd33)", "size cast width must be in"),
        ("count_steps(5'd5)", "count_steps({4'd0, rst_n})", "procedural for requires constant loop control"),
        ("if ($high(WideLayout) != 165)", "if ($high(WideLayout) != 166)", "constant table layout mismatch"),
    ):
        (workspace / "reset_guard.sv").write_text(source.replace(before, after), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-four-state", project, "--property", "Simple_A",
                                   "--evidence-dir", workspace / "invalid", "--steps", "1"],
                                  cwd=workspace, capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def four_state_leading_delay_disable(cwd):
    workspace = cwd / "four-state-leading-delay-disable"
    workspace.mkdir()
    source = """
module delayed_disable(input logic clk, rst_n, input logic [3:0] data, output logic [3:0] q);
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= data;
    end
    FirstGap_A: assert property (@(posedge clk) disable iff (!rst_n)
        ##1 $past(__q3a_async_reset_between_rst_n) |=> 1'b0);
    SecondGap_A: assert property (@(posedge clk) disable iff (!rst_n)
        ##1 __q3a_async_reset_between_rst_n |=> 1'b0);
    Middle_A: assert property (@(posedge clk) disable iff (!rst_n) ##1 !rst_n |=> 1'b0);
    History_A: assert property (@(posedge clk) disable iff (!rst_n) ##1 1'b1 |=> q === $past(data));
    Live_C: cover property (@(posedge clk) disable iff (!rst_n)
        ##1 (data === 4'bxz01) |=> q === $past(data));
    Cancelled_C: cover property (@(posedge clk) disable iff (!rst_n)
        ##1 $past(__q3a_async_reset_between_rst_n) |=> 1'b1);
    Bad_A: assert property (@(posedge clk) disable iff (!rst_n) ##1 1'b1 |=> 1'b0);
endmodule
"""
    project = project_from(workspace, "delayed_disable", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    flags = ("--steps", "2", "--assume-binary-async-reset")
    for name in ("FirstGap_A", "SecondGap_A", "Middle_A", "History_A"):
        proof = workspace / name
        args = (project, "--property", name, "--evidence-dir", proof, *flags)
        assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
        checked = claim("dev-verify-four-state", *args, cwd=workspace)
        assert checked["status"] == "REVALIDATED"
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
            "--model-sha256", checked["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
            cwd=workspace, executable=CHECKER)
    for name, status in (("Live_C", "COVERED"), ("Bad_A", "COUNTEREXAMPLE")):
        args = (project, "--property", name, "--evidence-dir", workspace / name, *flags)
        save = ("--save-witness",) if status == "COUNTEREXAMPLE" else ()
        assert claim("dev-prove-four-state", *args, *save, cwd=workspace)["status"] == status
        checked = claim("dev-verify-four-state", *args, cwd=workspace)
        assert checked["status"] == status and checked["source_replayed"], checked
        assert checked["antecedent_end_sample"] == 1, checked
        assert [frame["rst_n"] for frame in checked["trace"]] == ["1"] * 3, checked
        assert [frame["__q3a_async_reset_between_rst_n"] for frame in checked["trace"][:2]] == ["0", "0"], checked
    assert claim("dev-prove-four-state", project, "--property", "Cancelled_C", "--evidence-dir",
                 workspace / "blocked", *flags, cwd=workspace, code=1)["status"] == "NOT_FOUND_WITHIN_BOUND"


def four_state_post_clock_disable(cwd):
    workspace = cwd / "four-state-post-clock-disable"
    workspace.mkdir()
    source = """
module post_disable(input logic clk, rst_n, perturb, output logic perturbed);
    if (1) begin : monitor
        always_ff @(posedge clk or negedge rst_n) begin
            if (!rst_n) perturbed <= 1'b0;
            else perturbed <= perturb;
        end
        New_A: assert property (@(posedge clk) disable iff (!rst_n || perturbed)
            perturb === 1'b1 |-> 1'b0);
        Old_C: cover property (@(posedge clk) disable iff (!rst_n || perturbed)
            perturbed === 1'b1 && perturb === 1'b0);
        Blocked_C: cover property (@(posedge clk) disable iff (!rst_n || perturbed)
            perturb === 1'b1);
        Bad_A: assert property (@(posedge clk) disable iff (!rst_n || perturbed)
            perturb === 1'b0 |-> 1'b0);
    end
endmodule
"""
    project = project_from(workspace, "post_disable", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    flags = ("--steps", "1", "--assume-binary-async-reset")
    proof = workspace / "proof"
    args = (project, "--property", "monitor.New_A", "--evidence-dir", proof, *flags)
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
    verified = claim("dev-verify-four-state", *args, cwd=workspace)
    assert verified["status"] == "REVALIDATED"
    assert "Q3A_PROOF_CHECK ACCEPTED" in run(
        "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
        "--model-sha256", verified["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
        cwd=workspace, executable=CHECKER)
    for name, status in (("Old_C", "COVERED"), ("Bad_A", "COUNTEREXAMPLE")):
        args = (project, "--property", f"monitor.{name}", "--evidence-dir", workspace / name, *flags)
        save = ("--save-witness",) if status == "COUNTEREXAMPLE" else ()
        assert claim("dev-prove-four-state", *args, *save, cwd=workspace)["status"] == status
        verified = claim("dev-verify-four-state", *args, cwd=workspace)
        assert verified["status"] == status and verified["source_replayed"], verified
        assert verified["signals"]["perturb"] == "0", verified
        if name == "Old_C":
            assert verified["signals"]["perturbed"] == "1", verified
    assert claim("dev-prove-four-state", project, "--property", "monitor.Blocked_C", "--evidence-dir",
                 workspace / "blocked", *flags, cwd=workspace, code=1)["status"] == "NOT_FOUND_WITHIN_BOUND"


def four_state_post_clock_leading_delay_disable(cwd):
    workspace = cwd / "four-state-post-clock-leading-delay-disable"
    workspace.mkdir()
    source = """
module post_clock_leading_disable(input logic clk, rst_n, go, perturb);
    logic perturbed_q;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) perturbed_q <= 1'b0;
        else perturbed_q <= perturb;
    end
    KeepReset_A: assume property (@(posedge clk) rst_n);
    Drive_A: assume property (@(posedge clk) go |-> (perturb && !$past(perturb)));
    Delayed_A: assert property (@(posedge clk) disable iff (!rst_n || perturbed_q)
        ##1 go |=> 1'b0);
    Cancelled_C: cover property (@(posedge clk) disable iff (!rst_n || perturbed_q)
        ##1 go |=> 1'b1);
    NoGuard_A: assert property (@(posedge clk) ##1 go |=> 1'b0);
endmodule
"""
    project = project_from(workspace, "post_clock_leading_disable", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    flags = ("--steps", "2", "--assume-binary-async-reset")
    proof_dir = workspace / "proof"
    args = (project, "--property", "Delayed_A", "--evidence-dir", proof_dir, *flags)
    proof = claim("dev-prove-four-state", *args, cwd=workspace)
    assert proof["status"] == "BOUNDED_PASS", proof
    verified = claim("dev-verify-four-state", *args, cwd=workspace)
    assert verified["status"] == "REVALIDATED", verified
    assert "Q3A_PROOF_CHECK ACCEPTED" in run(
        "--check-drat", proof_dir / "query.cnf", proof_dir / "proof.q3adrat",
        "--model-sha256", verified["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
        cwd=workspace, executable=CHECKER)

    cover_args = (project, "--property", "Cancelled_C", "--evidence-dir", workspace / "cancelled-cover", *flags)
    assert claim("dev-prove-four-state", *cover_args, cwd=workspace, code=1)["status"] == "NOT_FOUND_WITHIN_BOUND"
    no_guard_args = (project, "--property", "NoGuard_A", "--evidence-dir", workspace / "no-guard", *flags)
    counterexample = claim("dev-prove-four-state", *no_guard_args, "--save-witness", cwd=workspace)
    assert counterexample["status"] == "COUNTEREXAMPLE", counterexample
    replayed = claim("dev-verify-four-state", *no_guard_args, cwd=workspace)
    assert replayed["status"] == "COUNTEREXAMPLE" and replayed["source_replayed"], replayed
    assert any(frame["go"] == "1" and frame["perturb"] == "1" and previous["perturb"] == "0"
               for previous, frame in zip(replayed["trace"], replayed["trace"][1:])), replayed["trace"]


def four_state_two_sample_disable(cwd):
    workspace = cwd / "four-state-two-sample-disable"
    workspace.mkdir()
    source = """
module disable_pair(input logic clk, rst_n, input logic [3:0] data, output logic [3:0] q);
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= 4'h0;
        else q <= data;
    end
    Sample_A: assert property (@(posedge clk) disable iff (!rst_n) !rst_n |=> 1'b0);
    End_A: assert property (@(posedge clk) disable iff (!rst_n) 1'b1 |=> rst_n);
    Gap_A: assert property (@(posedge clk) disable iff (!rst_n)
        (rst_n && __q3a_async_reset_between_rst_n) |=> 1'b0);
    History_A: assert property (@(posedge clk) disable iff (!rst_n) 1'b1 |=> q === $past(data));
    Bad_A: assert property (@(posedge clk) disable iff (!rst_n) 1'b1 |=> 1'b0);
    Live_C: cover property (@(posedge clk) disable iff (!rst_n)
        data === 4'bxz01 |=> q === $past(data));
    Gap_C: cover property (@(posedge clk) disable iff (!rst_n)
        __q3a_async_reset_between_rst_n |=> 1'b1);
endmodule
"""
    project = project_from(workspace, "disable_pair", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    flags = ("--steps", "1", "--assume-binary-async-reset")
    for name in ("Sample_A", "End_A", "Gap_A", "History_A"):
        proof = workspace / name
        args = (project, "--property", name, "--evidence-dir", proof, *flags)
        assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
        verified = claim("dev-verify-four-state", *args, cwd=workspace)
        assert verified["status"] == "REVALIDATED"
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
            "--model-sha256", verified["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
            cwd=workspace, executable=CHECKER)
    for name, status in (("Live_C", "COVERED"), ("Bad_A", "COUNTEREXAMPLE")):
        args = (project, "--property", name, "--evidence-dir", workspace / name, *flags)
        save = ("--save-witness",) if status == "COUNTEREXAMPLE" else ()
        assert claim("dev-prove-four-state", *args, *save, cwd=workspace)["status"] == status
        verified = claim("dev-verify-four-state", *args, cwd=workspace)
        assert verified["status"] == status and verified["source_replayed"], verified
        trace = verified["trace"]
        assert trace[0]["rst_n"] == trace[1]["rst_n"] == "1", verified
        assert trace[0]["__q3a_async_reset_between_rst_n"] == "0", verified
    assert claim("dev-prove-four-state", project, "--property", "Gap_C", "--evidence-dir",
                 workspace / "blocked", *flags, cwd=workspace, code=1)["status"] == "NOT_FOUND_WITHIN_BOUND"
    project.with_suffix(".sv").write_text(source.replace("disable iff (!rst_n)", "disable iff (rst_n)"),
                                        encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-lower-four-state", project], cwd=workspace,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "must match one modeled binary asynchronous reset" in rejected.stderr


def four_state_generated_packed_scopes(cwd):
    workspace = cwd / "four-state-generated-packed-scopes"
    workspace.mkdir()
    project = project_from(workspace, "top_scope", """
module leaf_scope(input logic [7:0] data, output logic [7:0] result);
    for (genvar lane = 0; lane < 2; lane++) begin : lanes
        typedef logic [1:0][1:0] lane_t;
        lane_t source_lane;
        assign source_lane = data[lane*4+3:lane*4];
        function automatic lane_t swap(input lane_t input_lane);
            lane_t temporary;
            temporary[0] = input_lane[0];
            temporary[1] = input_lane[1];
            if (lane == 0) return input_lane;
            return {<<2{temporary}};
        endfunction
        assign result[lane*4 +: 4] = swap(source_lane);
    end
endmodule
module top_scope(input logic clk, rst_n, input logic [7:0] left_data, right_data,
    output logic [7:0] left_result, right_result, top_result);
    leaf_scope left_leaf(.data(left_data), .result(left_result));
    leaf_scope right_leaf(.data(right_data), .result(right_result));
    for (genvar lane = 0; lane < 2; lane++) begin : top_lanes
        logic [1:0][1:0] word_bits;
        int signed signed_word;
        integer unsigned unbound_word;
        assign word_bits = left_data[lane*4+3:lane*4];
        assign signed_word = $signed(word_bits);
        always_comb top_result[lane*4+3:lane*4] = {word_bits[0], word_bits[1]};
        Generated_A: assert property (@(posedge clk) disable iff (!rst_n)
            top_result[lane*4+3:lane*4] === {word_bits[0], word_bits[1]} &&
            signed_word === {{28{word_bits[1][1]}}, word_bits} &&
            unbound_word === 32'bx);
        History_A: assert property (@(posedge clk) ##1
            $stable(unbound_word) && ($stable(word_bits) === (word_bits === $past(word_bits))));
    end
    Layout_A: assert property (@(posedge clk)
        left_result === {left_data[5:4], left_data[7:6], left_data[3:0]} &&
        right_result === {right_data[5:4], right_data[7:6], right_data[3:0]} &&
        top_result === {left_data[5:4], left_data[7:6], left_data[1:0], left_data[3:2]});
    Separate_C: cover property (@(posedge clk)
        left_data === 8'bxz010010 && right_data === 8'b10zx0011 &&
        left_result === 8'b01xz0010 && right_result === 8'bzx100011);
endmodule
""")
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    for prop in ("Layout_A", "top_lanes[0].Generated_A", "top_lanes[1].Generated_A", "top_lanes[1].History_A"):
        proof = workspace / prop
        args = (project, "--property", prop, "--evidence-dir", proof, "--steps", "1")
        assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
        result = claim("dev-verify-four-state", *args, cwd=workspace)
        assert result["status"] == "REVALIDATED"
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
            "--model-sha256", result["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
            cwd=workspace, executable=CHECKER)
    witness = workspace / "witness"
    args = (project, "--property", "Separate_C", "--evidence-dir", witness, "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "COVERED"
    result = claim("dev-verify-four-state", *args, cwd=workspace)
    assert result["status"] == "COVERED" and result["source_replayed"], result


def four_state_named_cast_and_split_drivers(cwd):
    workspace = cwd / "four-state-named-cast-and-split-drivers"
    workspace.mkdir()
    source = """
package cast_types;
    typedef enum logic [1:0] {BRANCH = 2'b01, JUMP = 2'b10} opcode_t;
endpackage
module packed_drivers(input logic clk, choose, msb, input logic [1:0] bits,
    output logic [2:0] result);
    assign result[2] = msb;
    always_comb begin
        if (choose)
            result[1:0] = cast_types::opcode_t'(bits);
        else
            result[1:0] = {result[2], bits[0]};
    end
    Layout_A: assert property (@(posedge clk)
        result === {msb, (choose === 1'b1 ? bits : {msb, bits[0]})});
    Count_A: assert property (@(posedge clk)
        $countones({1'bz, bits, 1'bx, 1'b1}) ===
            (32'd1 + (bits[0] === 1'b1) + (bits[1] === 1'b1))
        && $onehot(bits) === ((bits[0] === 1'b1) ^ (bits[1] === 1'b1))
        && $onehot0(bits) === !(bits === 2'b11));
endmodule
"""
    project = project_from(workspace, "packed_drivers", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    for name in ("Layout_A", "Count_A"):
        proof = workspace / name
        args = (project, "--property", name, "--evidence-dir", proof, "--steps", "1")
        assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
        checked = claim("dev-verify-four-state", *args, cwd=workspace)
        assert checked["status"] == "REVALIDATED"
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
            "--model-sha256", checked["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
            cwd=workspace, executable=CHECKER)
    rtl = workspace / "packed_drivers.sv"
    for before, after, diagnostic in (
        ("        else\n            result[1:0] = {result[2], bits[0]};", "", "not assigned on every control path"),
        ("assign result[2] = msb;", "assign result[2:1] = {msb, bits[1]};", "drive packed bit offset"),
    ):
        rtl.write_text(source.replace(before, after), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-four-state", project, "--property", "Layout_A",
                                   "--evidence-dir", workspace / "rejected", "--steps", "1"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def four_state_struct_input_and_display(cwd):
    workspace = cwd / "four-state-struct-input-and-display"
    workspace.mkdir()
    source = """
package types;
    typedef enum logic [1:0] {OFF, ACTIVE} mode_t;
    typedef struct packed {logic lock; mode_t mode; logic read, write, exec;} config_t;
endpackage
module diag(input logic clk, enable, input types::config_t cfg, output logic allowed);
    function automatic logic check_lock(types::config_t arg);
        logic unused_mode = ^arg.mode;
        return arg.lock ? arg.exec & !arg.write : 1'b0;
    endfunction
    assign allowed = check_lock(cfg);
    always_ff @(negedge clk) begin
        if (enable) begin
            $display("%t %h", $time, {cfg.read, allowed});
        end
    end
    Rule_A: assert property (@(posedge clk)
        allowed === (cfg[5] ? cfg[0] & !cfg[1] : 1'b0));
endmodule
"""
    project = project_from(workspace, "diag", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    proof = workspace / "proof"
    args = (project, "--property", "Rule_A", "--evidence-dir", proof, "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "REVALIDATED"
    assert "Q3A_PROOF_CHECK ACCEPTED" in run(
        "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
        "--model-sha256", checked["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
        cwd=workspace, executable=CHECKER)
    rtl = workspace / "diag.sv"
    for before, after, diagnostic in (
        ('$display("%t %h", $time, {cfg.read, allowed});', "allowed <= 1'b0;", "conflicts with a sequential driver"),
        ('$display("%t %h", $time, {cfg.read, allowed});', '$fatal(1, "stop");', "unsupported task call '$fatal'"),
        ("if (enable)", "if (check_lock(cfg))", "cannot call functions"),
    ):
        rtl.write_text(source.replace(before, after), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-four-state", project, "--property", "Rule_A",
                                   "--evidence-dir", workspace / "reject", "--steps", "1"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def four_state_unused_clock_tap(cwd):
    workspace = cwd / "four-state-unused-clock-tap"
    workspace.mkdir()
    source = """
module unused_clock(input logic clk, data, output logic result);
    logic tap, unused_copy;
    assign tap = clk;
    assign unused_copy = tap;
    assign result = data;
    Match_A: assert property (@(posedge clk) result === data);
endmodule
"""
    project = project_from(workspace, "unused_clock", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    args = (project, "--property", "Match_A", "--evidence-dir", workspace / "proof", "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
    assert claim("dev-verify-four-state", *args, cwd=workspace)["status"] == "REVALIDATED"
    project.with_suffix(".sv").write_text(source.replace("assign result = data;", "assign result = unused_copy;"),
                                        encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-prove-four-state", *args], cwd=workspace,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "sampling clock cannot also be used as data" in rejected.stderr


def four_state_sample_cone(cwd):
    workspace = cwd / "four-state-sample-cone"
    workspace.mkdir()
    source = """
module sample_cone(input logic clk, data, input logic [15:0] a, b,
                   output logic q1, q2, output logic [15:0] unrelated);
    always_ff @(posedge clk) begin
        q1 <= data;
        q2 <= q1;
    end
    assign unrelated = a * b;
    Drive_M: assume property (@(posedge clk) data === 1'b1);
    Pipeline_A: assert property (@(posedge clk) 1'b1 |-> ##2 q2 === 1'b1);
    Pipeline_C: cover property (@(posedge clk) q2 === 1'b1);
endmodule
"""
    project = project_from(workspace, "sample_cone", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    queries = []
    for name, rtl in (("multiply", source), ("xor", source.replace("a * b", "a ^ b"))):
        project.with_suffix(".sv").write_text(rtl, encoding="utf-8")
        proof = workspace / name
        args = (project, "--property", "Pipeline_A", "--evidence-dir", proof, "--steps", "2")
        assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
        assert claim("dev-verify-four-state", *args, cwd=workspace)["status"] == "REVALIDATED"
        queries.append((proof / "query.cnf").read_bytes())
    assert queries[0] == queries[1]
    args = (project, "--property", "Pipeline_C", "--evidence-dir", workspace / "cover", "--steps", "2")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "COVERED"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "COVERED" and checked["source_replayed"], checked


def four_state_fixed_inputs(cwd):
    workspace = cwd / "four-state-fixed-inputs"
    workspace.mkdir()
    source = """
module fixed_inputs(input logic clk, mask, spare, gate, input logic [1:0] data, known_data);
    Drive_M: assume property (@(posedge clk) (2'bxz === data) && ({mask, spare} === {1'b0, 1'bz}));
    Known_M: assume property (@(posedge clk) !$isunknown({known_data, {mask, gate}}));
    Guarded_M: assume property (@(posedge clk) disable iff (mask === 1'b0) gate === 1'b0);
    Values_A: assert property (@(posedge clk) data === 2'bxz && mask === 1'b0 && spare === 1'bz);
    Free_C: cover property (@(posedge clk) gate === 1'b1 && data === 2'bxz
        && mask === 1'b0 && known_data === 2'b10);
    Other_C: cover property (@(posedge clk) known_data === 2'b01);
endmodule
"""
    project = project_from(workspace, "fixed_inputs", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    args = (project, "--property", "Values_A", "--evidence-dir", workspace / "proof", "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
    assert claim("dev-verify-four-state", *args, cwd=workspace)["status"] == "REVALIDATED"
    args = (project, "--property", "Free_C", "--evidence-dir", workspace / "cover", "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "COVERED"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "COVERED" and checked["source_replayed"], checked
    assert any(frame["data"] == "xz" and frame["spare"] == "z" and frame["gate"] == "1"
               and frame["known_data"] == "10"
               for frame in checked["trace"])
    args = (project, "--property", "Other_C", "--evidence-dir", workspace / "other", "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "COVERED"
    assert claim("dev-verify-four-state", *args, cwd=workspace)["source_replayed"]
    conflict = "Conflict_M: assume property (@(posedge clk) !$isunknown(data));"
    project.with_suffix(".sv").write_text(source.replace("endmodule", conflict + "\nendmodule"), encoding="utf-8")
    args = (project, "--property", "Values_A", "--evidence-dir", workspace / "conflict", "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace, code=1)["status"] == "INCONSISTENT"
    temporal = source.replace(
        "Known_M: assume property (@(posedge clk) !$isunknown({known_data, {mask, gate}}));",
        """KnownLater_M: assume property (@(posedge clk) !$isunknown(known_data) or (1'b1 ##2 1'b1));
    FixedLater_M: assume property (@(posedge clk) (known_data === 2'b00) or (1'b1 ##2 1'b1));
    UnknownNow_C: cover property (@(posedge clk) $isunknown(known_data));""",
    )
    project.with_suffix(".sv").write_text(temporal, encoding="utf-8")
    args = (project, "--property", "UnknownNow_C", "--evidence-dir", workspace / "pending", "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace, code=1)["status"] == "WITNESS_PENDING_ASSUMPTION"
    checked = claim("dev-verify-four-state", *args, cwd=workspace, code=1)
    assert checked["status"] == "WITNESS_PENDING_ASSUMPTION" and checked["source_replayed"], checked


def four_state_extended_sample_bound(cwd):
    workspace = cwd / "four-state-extended-sample-bound"
    workspace.mkdir()
    project = project_from(workspace, "long_counter", """
module long_counter(input logic clk);
    logic started;
    logic unused;
    logic [8:0] count;
    always_ff @(posedge clk) started <= 1'b1;
    always_ff @(posedge clk)
        if (started !== 1'b1) count <= 9'd0;
        else count <= count + 9'd1;
    Complete_C: cover property (@(posedge clk) count === 9'd256);
endmodule
""")
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    model = claim("dev-lower-four-state", project, cwd=workspace)
    assert all(signal["name"] != "unused" for signal in model["signals"])
    args = (project, "--property", "Complete_C", "--evidence-dir", workspace / "cover")
    result = claim("dev-prove-four-state", *args, "--steps", "257", cwd=workspace)
    assert result["status"] == "COVERED" and result["match_sample"] == 257, result
    checked = claim("dev-verify-four-state", *args, "--steps", "257", cwd=workspace)
    assert checked["source_replayed"] and checked["witness_sha256"] == result["witness_sha256"]
    rejected = run("dev-prove-four-state", *args, "--steps", "513", cwd=workspace, code=2)
    assert json.loads(rejected)["status"] == "REJECTED"
    stimulus = workspace / "stimulus.q3astimulus"
    waveform = workspace / "replay.vcd"
    replay_args = (project, "--property", "Complete_C", "--stimulus", stimulus)
    header = b"Q3A_FOUR_STATE_STIMULUS_1\n"
    stimulus.write_bytes(header + b"\n" * 258)
    replayed = claim("dev-replay-four-state", *replay_args, "--steps", "257", "--vcd", waveform, cwd=workspace)
    assert replayed["status"] == "TRACE_COVERED" and replayed["match_sample"] == 257, replayed
    assert waveform.is_file() and replayed["vcd_sha256"]
    assert "proof_sha256" not in replayed and "query_sha256" not in replayed
    assert claim("dev-replay-four-state", *replay_args, "--steps", "256", cwd=workspace, code=2)["status"] == "REJECTED"
    stimulus.write_bytes(header + b"\n" * 257)
    assert claim("dev-replay-four-state", *replay_args, "--steps", "256", cwd=workspace, code=1)["status"] == "TRACE_NO_MATCH"
    rtl = project.with_suffix(".sv")
    rtl.write_text(rtl.read_text(encoding="utf-8").replace("count === 9'd256);",
        "count === 9'd256 && $isunknown(unused));"), encoding="utf-8")
    assert claim("dev-replay-four-state", *replay_args, "--steps", "256", cwd=workspace, code=2)["status"] == "REJECTED"

    source = """
module stimulus_assumption(input logic clk, en);
    Input_M: assume property (@(posedge clk) en);
    Reach_C: cover property (@(posedge clk) 1'b1);
endmodule
"""
    project = project_from(workspace, "stimulus_assumption", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    replay_args = (project, "--property", "Reach_C", "--stimulus", stimulus, "--steps", "1")
    for malformed, message in (
        (b"1\n00\n", "sample boundary at sample 1 (expected newline after 1 bits)"),
        (b"1\n\n", "at sample 1 while reading en (expected 1 bits per sample)"),
    ):
        stimulus.write_bytes(header + malformed)
        rejected = subprocess.run([SOURCE, "dev-replay-four-state", *replay_args], cwd=workspace,
                                  capture_output=True, text=True)
        assert rejected.returncode == 2 and message in rejected.stderr, rejected.stderr
    stimulus.write_bytes(header + b"1\n0\n")
    assert claim("dev-replay-four-state", *replay_args, cwd=workspace, code=2)["status"] == "REJECTED"
    project.with_suffix(".sv").write_text(source.replace("clk) en);", "clk) en |=> en);"), encoding="utf-8")
    assert claim("dev-replay-four-state", *replay_args, cwd=workspace, code=2)["status"] == "REJECTED"
    stimulus.write_bytes(header + b"0\n1\n")
    assert claim("dev-replay-four-state", *replay_args, cwd=workspace, code=1)["status"] == "TRACE_PENDING_ASSUMPTION"
    assertions = """
    logic abort_q;
    always_ff @(posedge clk) abort_q <= !en;
    Same_A: assert property (@(posedge clk) en);
    Delayed_A: assert property (@(posedge clk) en |=> en);
    Deferred_A: assert property (@(posedge clk) !en |=> en);
    Disabled_A: assert property (@(posedge clk) disable iff (abort_q) en);
"""
    project.with_suffix(".sv").write_text(
        source.replace("    Input_M: assume property (@(posedge clk) en);", assertions), encoding="utf-8")
    stimulus.write_bytes(header + b"1\n0\n")
    result = claim("dev-replay-four-state", *replay_args, "--check-assertions", cwd=workspace, code=1)
    assert result["status"] == "TRACE_ASSERTION_FAILURE" and result["cover_status"] == "TRACE_COVERED", result
    assert result["assertion_failures"] == 2 and result["first_assertion_failure_sample"] == 1
    checks = {row["name"]: row for row in result["assertions"]}
    assert checks["Same_A"]["checked_obligations"] == 2 and checks["Same_A"]["first_failure_sample"] == 1
    assert checks["Delayed_A"]["checked_obligations"] == 1 and checks["Delayed_A"]["first_failure_sample"] == 1
    assert checks["Deferred_A"]["checked_obligations"] == 0 and checks["Deferred_A"]["pending_attempts"] == 1
    assert checks["Disabled_A"]["checked_obligations"] == 1 and "first_failure_sample" not in checks["Disabled_A"]

    assertion_replay = (project, "--stimulus", stimulus, "--steps", "1")
    assert claim("dev-replay-four-state", *assertion_replay, cwd=workspace, code=2)["status"] == "REJECTED"
    assert claim("dev-replay-four-state", project, "--stimulus", stimulus, "--check-assertions",
                 cwd=workspace, code=2)["status"] == "REJECTED"
    result = claim("dev-replay-four-state", *assertion_replay, "--check-assertions", cwd=workspace, code=1)
    assert result["status"] == "TRACE_ASSERTION_FAILURE" and result["assertion_failures"] == 2, result
    assert not {"property", "cover_status", "match_sample"} & result.keys(), result

    rtl = project.with_suffix(".sv")
    rtl.write_text(rtl.read_text(encoding="utf-8").replace(
        "endmodule", "Early_A: assert property (@(posedge clk) !en);\nendmodule"), encoding="utf-8")
    waveform = workspace / "assertion_failure.vcd"
    result = claim("dev-replay-four-state", *assertion_replay, "--check-assertions", "--vcd", waveform,
                   cwd=workspace, code=1)
    assert result["assertion_failures"] == 3 and result["first_assertion_failure_sample"] == 0, result
    vcd = waveform.read_text(encoding="utf-8")
    failure_id = next(line.split()[3] for line in vcd.splitlines()
                      if line.startswith("$var ") and line.split()[4] == r"\failure_sample")
    at_zero, at_one = vcd.split("\n#0\n")[1].split("\n#1\n")
    assert f"1{failure_id}" in at_zero.splitlines() and f"0{failure_id}" in at_one.splitlines()

    # Use an assertion-only design and exercise zero, completed and pending obligations.
    for property_text, bits, expected, code in (
        ("en |-> en", b"0\n0\n", "TRACE_NO_ASSERTION_OBLIGATIONS", 1),
        ("en |-> en", b"0\n1\n", "TRACE_ASSERTIONS_CHECKED", 0),
        ("en |=> en", b"0\n1\n", "TRACE_ASSERTIONS_PENDING", 1),
    ):
        project.with_suffix(".sv").write_text(
            f"module stimulus_assumption(input logic clk, en);\n"
            f"Test_A: assert property (@(posedge clk) {property_text});\nendmodule\n", encoding="utf-8")
        stimulus.write_bytes(header + bits)
        result = claim("dev-replay-four-state", *assertion_replay, "--check-assertions", cwd=workspace, code=code)
        assert result["status"] == expected and result["assertion_failures"] == 0, result
        assert "first_assertion_failure_sample" not in result, result

    project.with_suffix(".sv").write_text("""module stimulus_assumption(input logic clk, en);
    Test_A: assert property (@(posedge clk) en |-> en);
    Request_M: assume property (@(posedge clk) en |=> en);
endmodule
""", encoding="utf-8")
    stimulus.write_bytes(header + b"0\n1\n")
    result = claim("dev-replay-four-state", *assertion_replay, "--check-assertions", cwd=workspace, code=1)
    assert result["status"] == "TRACE_PENDING_ASSUMPTION" and result["assertion_failures"] == 0, result


def four_state_dynamic_bit_writes(cwd):
    workspace = cwd / "four-state-dynamic-bit-writes"
    workspace.mkdir()
    source = """
module bit_writes(input logic clk, input logic signed [2:0] index, input logic value,
                  output logic [-1:2] ascending, output logic [3:0] descending);
    always_comb begin
        ascending = 4'b0000;
        descending = 4'b0000;
        ascending[index] = value;
        descending[index] = value;
    end
    Layout_A: assert property (@(posedge clk)
        ascending === {(index === -3'sd1 ? value : 1'b0), (index === 3'sd0 ? value : 1'b0),
                       (index === 3'sd1 ? value : 1'b0), (index === 3'sd2 ? value : 1'b0)}
        && descending === {(index === 3'sd3 ? value : 1'b0), (index === 3'sd2 ? value : 1'b0),
                           (index === 3'sd1 ? value : 1'b0), (index === 3'sd0 ? value : 1'b0)});
    Unknown_C: cover property (@(posedge clk)
        index === 3'b0xz && value === 1'bz && ascending === 4'b0000 && descending === 4'b0000);
endmodule
"""
    project = project_from(workspace, "bit_writes", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    proof = workspace / "proof"
    args = (project, "--property", "Layout_A", "--evidence-dir", proof, "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "REVALIDATED"
    assert "Q3A_PROOF_CHECK ACCEPTED" in run(
        "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
        "--model-sha256", checked["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
        cwd=workspace, executable=CHECKER)
    args = (project, "--property", "Unknown_C", "--evidence-dir", workspace / "cover", "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "COVERED"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "COVERED" and checked["source_replayed"], checked
    project.with_suffix(".sv").write_text(source.replace("        ascending = 4'b0000;\n", ""), encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-lower-four-state", project], cwd=workspace,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "not assigned on every control path" in rejected.stderr


def four_state_dynamic_array_element_writes(cwd):
    workspace = cwd / "four-state-dynamic-array-element-writes"
    workspace.mkdir()
    project = project_from(workspace, "array_element_writes", """
module array_element_writes(input logic clk, input logic signed [2:0] index,
    input logic [3:0] value, output logic [3:0] asc[-1:1], desc[1:-1]);
    always_ff @(posedge clk) begin
        asc[index] <= value;
        desc[index] <= value;
    end
    Layout_A: assert property (@(posedge clk) 1'b1 |=>
        asc[-1] === (($past(index) === -3'sd1) ? $past(value) : $past(asc[-1])) &&
        asc[0] === (($past(index) === 3'sd0) ? $past(value) : $past(asc[0])) &&
        asc[1] === (($past(index) === 3'sd1) ? $past(value) : $past(asc[1])) &&
        desc[-1] === (($past(index) === -3'sd1) ? $past(value) : $past(desc[-1])) &&
        desc[0] === (($past(index) === 3'sd0) ? $past(value) : $past(desc[0])) &&
        desc[1] === (($past(index) === 3'sd1) ? $past(value) : $past(desc[1])));
    Unknown_C: cover property (@(posedge clk)
        (index === 3'b0xz && value === 4'b0x1z) ##1
        (asc[0] === $past(asc[0]) && desc[0] === $past(desc[0])));
endmodule
""")
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    proof = workspace / "proof"
    args = (project, "--property", "Layout_A", "--evidence-dir", proof, "--steps", "2")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "REVALIDATED"
    assert "Q3A_PROOF_CHECK ACCEPTED" in run(
        "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
        "--model-sha256", checked["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
        cwd=workspace, executable=CHECKER)
    args = (project, "--property", "Unknown_C", "--evidence-dir", workspace / "cover", "--steps", "2")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "COVERED"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "COVERED" and checked["source_replayed"], checked


def four_state_large_unpacked_arrays(cwd):
    # Issue 10: shapes above 4096 bits elaborate; unsupported storage has a sized diagnostic.
    workspace = cwd / "four-state-large-unpacked-arrays"
    workspace.mkdir()

    def memory(top, depth, width, address):
        project = project_from(workspace, top, f"""
module {top}(input logic clk, we, input logic [{address - 1}:0] aw, ar,
    input logic [{width - 1}:0] dw, output logic [{width - 1}:0] qr);
    logic [{width - 1}:0] store [0:{depth - 1}];
    always_ff @(posedge clk) begin
        if (we) store[aw] <= dw;
        qr <= store[ar];
    end
    Write_C: cover property (@(posedge clk) we === 1'b1 && aw === {address}'d{depth - 1});
endmodule
""")
        with project.open("a", encoding="utf-8") as manifest:
            manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
        return project

    for depth, width, address in ((128, 32, 7), (128, 33, 7), (256, 32, 8), (1024, 32, 10)):
        run("--elaborate-project", memory(f"store_{depth}x{width}", depth, width, address), cwd=workspace)

    def rejected(code, *args):
        result = subprocess.run([SOURCE, *args], cwd=workspace, capture_output=True, encoding="utf-8", timeout=60)
        assert result.returncode == code, (result.returncode, result.stdout, result.stderr)
        return result.stderr

    assert "32768 x 33 = 1081344 bits exceeds the 1048576-bit elaboration limit" in rejected(
        1, "--elaborate-project", memory("store_over", 32768, 33, 15))
    large = memory("store_model", 1024, 33, 10)
    assert "(1024 x 33 = 33792 bits) exceeds the 32768-bit four-state transition storage limit" in rejected(
        2, "dev-prove-four-state", large, "--property", "Write_C", "--evidence-dir",
        workspace / "rejected", "--steps", "1")
    single_clock = memory("store_single_clock", 1024, 32, 10)
    assert "four-state proof storage exceeds the SAT encoding width" in rejected(
        2, "dev-prove-four-state", single_clock, "--property", "Write_C", "--evidence-dir",
        workspace / "single-clock", "--steps", "1")
    medium = memory("store_medium", 128, 33, 7)
    args = (medium, "--property", "Write_C", "--evidence-dir", workspace / "cover", "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "COVERED"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "COVERED" and checked["source_replayed"], checked
    # Independent clocks use the explicit schedule, which stores the full 1024 x 32 SRAM.
    sram = project_from(workspace, "sram_two_clocks", """
module sram_two_clocks(input logic wclk, rclk, we, re, input logic [9:0] aw, ar,
    input logic [31:0] dw, output logic [31:0] qr);
    logic [31:0] store [0:1023];
    always_ff @(posedge wclk) if (we) store[aw] <= dw;
    always_ff @(posedge rclk) if (re) qr <= store[ar];
endmodule
""")
    with sram.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    args = (sram, "--expect", "qr", "x" * 32, "--evidence-dir", workspace / "sram", "--steps", "0")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
    assert claim("dev-verify-four-state", *args, cwd=workspace)["status"] == "REVALIDATED"


def four_state_generated_array_reset(cwd):
    workspace = cwd / "four-state-generated-array-reset"
    workspace.mkdir()
    source = """
module array_reset(input logic clk, rst_n, input logic [1:0] wr_en,
                   input logic [3:0] data[2], output logic [3:0] q[2]);
    for (genvar i = 0; i < 2; i++) begin : lanes
        always_ff @(posedge clk or negedge rst_n) begin
            if (!rst_n) q[i] <= '0;
            else if (wr_en[i]) q[i] <= data[i];
        end
        Reset_A: assert property (@(posedge clk)
            (!rst_n || __q3a_async_reset_between_rst_n) |=> q[i] === 4'b0);
        Write_A: assert property (@(posedge clk)
            (rst_n && !__q3a_async_reset_between_rst_n && wr_en[i] === 1'b1)
            |=> q[i] === $past(data[i]));
        Hold_A: assert property (@(posedge clk)
            (rst_n && !__q3a_async_reset_between_rst_n && wr_en[i] !== 1'b1)
            |=> q[i] === $past(q[i]));
    end
    Interval_C: cover property (@(posedge clk)
        (rst_n && !__q3a_async_reset_between_rst_n && wr_en === 2'b11 &&
            data[0] === 4'b1xz0 && data[1] === 4'h7)
        ##1 (rst_n && __q3a_async_reset_between_rst_n && q[0] === 4'b1xz0 && q[1] === 4'h7)
        ##1 (rst_n && q[0] === 4'b0 && q[1] === 4'b0));
endmodule
"""
    project = project_from(workspace, "array_reset", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    flags = ("--steps", "2", "--assume-binary-async-reset")
    for name in ("lanes[0].Reset_A", "lanes[1].Reset_A", "lanes[0].Write_A", "lanes[1].Hold_A"):
        proof = workspace / name
        args = (project, "--property", name, "--evidence-dir", proof, *flags)
        assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
        checked = claim("dev-verify-four-state", *args, cwd=workspace)
        assert checked["status"] == "REVALIDATED"
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
            "--model-sha256", checked["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
            cwd=workspace, executable=CHECKER)
    args = (project, "--property", "Interval_C", "--evidence-dir", workspace / "cover", *flags)
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "COVERED"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "COVERED" and checked["source_replayed"], checked
    project.with_suffix(".sv").write_text(source.replace("q[i] <= '0;", "q[i] <= data[i];"), encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-lower-four-state", project], cwd=workspace,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "requires a constant value" in rejected.stderr


def four_state_binary_async_reset(cwd):
    workspace = cwd / "four-state-binary-async-reset"
    workspace.mkdir()
    project = project_from(workspace, "reset_top", """
module bank(input logic clk, rst_n, input logic [3:0] data, output logic [3:0] q);
    if (1) begin : active
        always @(posedge clk, negedge rst_n) begin
            if (!rst_n) q <= 4'h6;
            else q <= ~data;
        end
    end
endmodule
module reset_top(input logic clk, rst_n, reset, input logic [3:0] data,
    output logic [3:0] q, q_copy, q_ff_comma, q_always_or, q_high);
    bank u_bank(.clk(clk), .rst_n(rst_n), .data(data), .q(q_copy));
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= 4'h9;
        else q <= data;
    end
    always_ff @(posedge clk, negedge rst_n) begin
        if (!rst_n) q_ff_comma <= 4'h5;
        else q_ff_comma <= data;
    end
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) q_always_or <= 4'ha;
        else q_always_or <= ~data;
    end
    always_ff @(posedge clk or posedge reset) begin
        if (reset) q_high <= 4'h3;
        else q_high <= data;
    end
    AtClock_A: assert property (@(posedge clk)
        !rst_n |=> q === 4'h9 && q_copy === 4'h6 &&
        q_ff_comma === 4'h5 && q_always_or === 4'ha);
    Gap_A: assert property (@(posedge clk)
        (rst_n && __q3a_async_reset_between_rst_n) |=> q === 4'h9 && q_copy === 4'h6 &&
        q_ff_comma === 4'h5 && q_always_or === 4'ha);
    High_A: assert property (@(posedge clk)
        (reset || __q3a_async_reset_between_reset) |=> q_high === 4'h3);
    Normal_A: assert property (@(posedge clk)
        (rst_n && !__q3a_async_reset_between_rst_n) |=> q === $past(data) && q_copy === ~$past(data) &&
            q_ff_comma === $past(data) && q_always_or === ~$past(data));
    Binary_A: assert property (@(posedge clk)
        !$isunknown(rst_n) && !$isunknown(__q3a_async_reset_between_rst_n) && !$isunknown(reset));
    Gap_C: cover property (@(posedge clk)
        (rst_n && __q3a_async_reset_between_rst_n && data === 4'h2) ##1
        (rst_n && q === 4'h9 && q_copy === 4'h6 &&
        q_ff_comma === 4'h5 && q_always_or === 4'ha));
endmodule
""")
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    flags = ("--steps", "1", "--assume-binary-async-reset")
    assert claim("dev-prove-four-state", project, "--property", "AtClock_A", "--evidence-dir",
                 workspace / "no-opt-in", "--steps", "1", cwd=workspace, code=2)["status"] == "REJECTED"
    for name in ("AtClock_A", "Gap_A", "High_A", "Normal_A", "Binary_A"):
        proof = workspace / name
        args = (project, "--property", name, "--evidence-dir", proof, *flags)
        assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
        checked = claim("dev-verify-four-state", *args, cwd=workspace)
        assert checked["status"] == "REVALIDATED" and checked["binary_async_reset_inputs"] == ["reset", "rst_n"]
        assert "Q3A_PROOF_CHECK ACCEPTED" in run(
            "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
            "--model-sha256", checked["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
            cwd=workspace, executable=CHECKER)
    args = (project, "--property", "Gap_C", "--evidence-dir", workspace / "cover", *flags)
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "COVERED"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "COVERED" and checked["source_replayed"], checked

    source = next(workspace.glob("*.sv"))
    original = source.read_text(encoding="utf-8")
    for index, (before, after) in enumerate((
        ("if (!rst_n) q <= 4'h9;", "if (!rst_n) q <= data;"),
        (".rst_n(rst_n)", ".rst_n(~rst_n)"),
        ("negedge rst_n) begin\n        if (!rst_n) q", "posedge rst_n) begin\n        if (rst_n) q"),
    )):
        source.write_text(original.replace(before, after), encoding="utf-8")
        assert claim("dev-prove-four-state", project, "--property", "AtClock_A", "--evidence-dir",
                     workspace / f"reject-{index}", *flags, cwd=workspace, code=2)["status"] == "REJECTED"


def checked_packed_reads(cwd):
    workspace = cwd / "checked-packed-reads"
    workspace.mkdir()
    project = project_from(workspace, "checked_packed", """
module checked_packed(input logic clk, input logic signed [3:0] idx,
    input logic [-1:3][2:0] ascending, input logic [3:-1][2:0] descending,
    input logic [5:2] shifted, output logic [5:0] selected,
    output logic selected_bit, output logic anchor);
    logic [5:0] expected;
    assign selected = {ascending[idx], descending[idx]};
    assign selected_bit = shifted[idx];
    always_ff @(posedge clk) begin anchor <= selected[0]; end
    always_comb begin
        case (idx)
            -4'sd1: expected = {ascending[-1], descending[-1]};
            4'sd0: expected = {ascending[0], descending[0]};
            4'sd1: expected = {ascending[1], descending[1]};
            4'sd2: expected = {ascending[2], descending[2]};
            default: expected = {ascending[3], descending[3]};
        endcase
    end
    p_data: assert property (@(posedge clk) (idx >= -4'sd1 && idx <= 4'sd3) |-> selected == expected);
    p_bit: assert property (@(posedge clk) (idx >= 4'sd2 && idx <= 4'sd5) |->
        selected_bit == (idx == 4'sd2 ? shifted[2] : idx == 4'sd3 ? shifted[3] :
                         idx == 4'sd4 ? shifted[4] : shifted[5]));
    c_high: cover property (@(posedge clk) idx == 4'sd4 && selected == 6'b111111);
    c_high_zero: cover property (@(posedge clk) idx == 4'sd4 && selected == 6'b000000);
    c_low: cover property (@(posedge clk) idx == -4'sd2 && selected == 6'b000000);
    c_negative: cover property (@(posedge clk) idx == -4'sd1 && selected == 6'b101010);
endmodule
""")
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v6\n")
    for name in ("p_data", "p_bit"):
        proof = workspace / name
        assert claim("dev-prove-events", project, "--property", name, "--output-dir", proof,
                     cwd=workspace)["status"] == "PROVEN"
        checked = claim("dev-verify-event-proof", project, "--property", name, "--evidence-dir", proof,
                        cwd=workspace)
        assert checked["status"] == "PROOF_REVALIDATED"
        for kind in ("initiation", "consecution", "safety"):
            assert "Q3A_PROOF_CHECK ACCEPTED" in run(
                "--check-drat", proof / (kind + ".cnf"), proof / (kind + ".q3adrat"),
                "--model-sha256", checked["certificate_model_sha256"], "--query-kind", "pdr-" + kind,
                cwd=workspace, executable=CHECKER)
    for name in ("c_high", "c_high_zero", "c_low", "c_negative"):
        witness = workspace / name
        assert claim("dev-check-events", project, "--property", name, "--output-dir", witness,
                     "--frames", "2", cwd=workspace)["status"] == "COVERED"
        assert claim("dev-verify-events", project, "--property", name, "--evidence-dir", witness,
                     cwd=workspace)["status"] == "REVALIDATED"


def enum_typed_parameters(cwd):
    workspace = cwd / "enum-parameters"
    workspace.mkdir()
    source = """
package settings;
    typedef enum logic signed [1:0] {IDLE=2'sd0, RUN=2'sb10, TEST=2'sd1} mode_t;
    typedef enum logic signed [1:0] {FOREIGN=2'sb10} foreign_t;
    typedef mode_t mode_alias_t;
    localparam mode_t RESET_MODE = IDLE;
    localparam mode_t TABLE[2] = '{RUN, TEST};
endpackage
module config_relay #(parameter settings::mode_t VALUE = settings::RESET_MODE)(
    output settings::mode_t selected);
    assign selected = VALUE;
endmodule
module config_decode(input settings::mode_t option_value, input settings::mode_t choices[2],
                     output logic test_mode, table_sign);
    assign test_mode = option_value == settings::TEST;
    assign table_sign = choices[0] < 0;
endmodule
module enum_params import settings::*;
    #(parameter mode_alias_t MODE = RESET_MODE, FALLBACK = TEST)
    (input logic clk,
     output mode_t selected, output logic selected_test, table_sign, generated_marker);
    localparam mode_t ACTIVE = MODE == RESET_MODE ? TABLE[1] : MODE;
    config_relay #(.VALUE(ACTIVE)) u_relay(.selected(selected));
    config_decode u_decode(.option_value(FALLBACK), .choices(TABLE),
                            .test_mode(selected_test), .table_sign(table_sign));
    if (MODE == RUN) begin : g_run
        assign generated_marker = 1'b1;
    end else begin : g_other
        assign generated_marker = 1'b0;
    end
    logic captured;
    always_ff @(posedge clk) captured <= selected_test;
    p_values: assert property (@(posedge clk)
        selected == (MODE == RESET_MODE ? 2'sd1 : MODE)
        && selected_test && table_sign && generated_marker == (MODE == RUN));
    p_default: assert property (@(posedge clk) selected == TEST && !generated_marker);
    p_override: assert property (@(posedge clk) selected == RUN && generated_marker);
endmodule
"""
    project = project_from(workspace, "enum_params", source)
    manifest = project.read_text(encoding="utf-8") + \
        "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
    for name, override, config_property in (
        ("default", "", "p_default"),
        ("override", "parameter MODE settings::RUN\n", "p_override"),
    ):
        project.write_text(manifest + override, encoding="utf-8")
        for prop in ("p_values", config_property):
            proof = workspace / f"{name}-{prop}"
            assert claim("dev-prove-events", project, "--property", prop, "--output-dir", proof,
                         cwd=workspace)["status"] == "PROVEN"
            assert claim("dev-verify-event-proof", project, "--property", prop,
                         "--evidence-dir", proof, cwd=workspace)["status"] == "PROOF_REVALIDATED"
    rtl = workspace / "enum_params.sv"
    for text, replacement, override in (
        ("MODE = RESET_MODE", "MODE = FOREIGN", ""),
        ("MODE = RESET_MODE", "MODE = 2'sb00", ""),
        (".VALUE(ACTIVE)", ".VALUE(1'b1 ? ACTIVE : FOREIGN)", ""),
        (".VALUE(ACTIVE)", ".VALUE(+ACTIVE)", ""),
        (".VALUE(ACTIVE)", ".VALUE(ACTIVE << 0)", ""),
        (".VALUE(ACTIVE)", ".VALUE(ACTIVE)", "parameter MODE settings::FOREIGN\n"),
    ):
        rtl.write_text(source.replace(text, replacement), encoding="utf-8")
        project.write_text(manifest + override, encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_values",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and "requires a value of the same enum type" in rejected.stderr, rejected.stderr


def packed_type_width_queries(cwd):
    workspace = cwd / "type-width"
    workspace.mkdir()
    (workspace / "size_types.sv").write_text("""
package size_types;
    localparam int WIDTH = 3;
    typedef logic [0:WIDTH-1] lane_t;
    typedef enum {READY, ACTIVE} mode_t;
    typedef struct packed {lane_t data; mode_t mode;} record_t;
    typedef logic [1:0][0:WIDTH-1] rows_t;
    localparam int RECORD_WIDTH = $bits(record_t);
    function automatic logic widths_match(input logic enable);
        return enable && $bits(record_t) == RECORD_WIDTH && $bits(rows_t) == 6;
    endfunction
endpackage
""", encoding="utf-8")
    project = project_from(workspace, "type_width", """
module width_relay(input logic [5:0] data, output logic [5:0] value);
    assign value = data;
endmodule
module type_width import size_types::*;
    #(parameter int COUNT = 2, parameter int MODE_WIDTH = $bits(mode_t))
    (input logic clk, enable,
     output logic [$bits(lane_t)+COUNT-1:0] collected, output logic [5:0] fed,
     output logic widths_valid);
    typedef logic [COUNT:0] range_t;
    localparam int COLUMN_COUNT = $bits(range_t);
    width_relay u_relay(.data({$bits(rows_t){enable}}), .value(fed));
    assign widths_valid = widths_match(enable) && MODE_WIDTH == 32 && RECORD_WIDTH == 35
        && COLUMN_COUNT == COUNT + 1 && $bits(logic [5:2]) == 4;
    for (genvar index=0; index < $bits(lane_t); index++) begin : g_collect
        localparam int COPY = $bits(lane_t);
        assign collected[index] = enable && COPY == 3;
    end
    assign collected[COUNT+2:3] = {COUNT{enable}};
    logic captured;
    always_ff @(posedge clk) captured <= widths_valid;
    p_values: assert property (@(posedge clk)
        widths_valid == enable && fed == {6{enable}} && collected == {COUNT+3{enable}});
endmodule
""")
    manifest = project.read_text(encoding="utf-8").replace('source systemverilog "type_width.sv"',
        'source systemverilog "size_types.sv"\nsource systemverilog "type_width.sv"')
    manifest += "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
    for name, override in (("default", ""), ("override", "parameter COUNT 4\n")):
        project.write_text(manifest + override, encoding="utf-8")
        proof = workspace / name
        assert claim("dev-prove-events", project, "--property", "p_values", "--output-dir", proof,
                     cwd=workspace)["status"] == "PROVEN"
        assert claim("dev-verify-event-proof", project, "--property", "p_values",
                     "--evidence-dir", proof, cwd=workspace)["status"] == "PROOF_REVALIDATED"
    rtl = workspace / "type_width.sv"
    source = rtl.read_text(encoding="utf-8")
    for replacement, diagnostic in (
        ("$bits(missing_signal)", "$bits expression must name a supported packed value, fixed array or array element"),
        ("$bits(mode_t)", "enum assignment requires a value of the same enum type"),
    ):
        injected = source.replace("    logic captured;", "    logic captured;\n"
            f"    mode_t probe;\n    assign probe = {replacement};")
        rtl.write_text(injected, encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_values",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def report_3012(cwd):
    run_report = Path(__file__).with_name("report_3012.py")
    subprocess.run([sys.executable, "-B", run_report, SOURCE, cwd / "report-3012"], check=True)


def unpacked_element_width_queries(cwd):
    root = cwd / "unpacked-element-width"
    root.mkdir()
    project = project_from(root, "element_width", """
module element_width #(parameter int WIDTH = 5)
    (input logic clk, rst_n, input logic [WIDTH-1:0] a, b, output logic [WIDTH-1:0] q);
    logic [WIDTH-1:0] words [0:3];
    localparam int ELEMENT_WIDTH = $bits(words[1]);
    localparam int OUTSIDE_WIDTH = $bits(words[-1]);
    logic [2:0] generate_checks;
    always_comb begin
        words[0] = a;
        for (int idx = 1; idx < 4; idx++)
            words[idx] = $bits(words[idx])'(words[idx-1] ^ b);
    end
    for (genvar stage = 1; stage < 4; stage++) begin : g_width
        assign generate_checks[stage-1] = $bits(words[stage]) == WIDTH;
    end
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0; else q <= words[3];
    p_width: assert property (@(posedge clk) disable iff (!rst_n)
        ELEMENT_WIDTH == WIDTH && OUTSIDE_WIDTH == WIDTH && $bits(words[1][0]) == 1 &&
        (&generate_checks) && words[3] == (a ^ b));
endmodule
""")
    manifest = project.read_text(encoding="utf-8") + "option profile Q3A-EVENT-MASK-R18\n"
    for width in (5, 9):
        project.write_text(manifest + f"parameter WIDTH {width}\n", encoding="utf-8")
        assert claim("--elaborate-project", project, "--json", cwd=root)["status"] == "ELABORATED"
        proof = root / f"proof-{width}"
        assert claim("prove-events", project, "--property", "p_width",
                     "--output-dir", proof, cwd=root)["status"] == "PROVEN"
        assert claim("verify-event-proof", project, "--property", "p_width",
                     "--evidence-dir", proof, cwd=root)["status"] == "PROOF_REVALIDATED"

    rtl = root / "element_width.sv"
    rtl.write_text(rtl.read_text(encoding="utf-8").replace(
        "$bits(words[1]);", "$bits(words[unknown_index]);"), encoding="utf-8")
    rejected = subprocess.run([SOURCE, "--elaborate-project", project, "--json"], cwd=root,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "$bits element index requires" in rejected.stderr, rejected.stderr


def packed_expression_width_queries(cwd):
    workspace = cwd / "packed-expression-width"
    workspace.mkdir()
    project = project_from(workspace, "bits_expression", """
module bits_expression #(parameter logic [31:0] WIDTH = 3)
    (input logic clk, input logic [WIDTH-1:0] value, output logic [WIDTH-1:0] casted);
    logic [WIDTH-1:0] packed_value;
    assign packed_value = value;
    assign casted = $bits(packed_value)'(value);
    p_identity: assert property (@(posedge clk) casted == value);
endmodule
""")
    project.write_text(
        project.read_text(encoding="utf-8") + "option profile Q3A-P0-R0.10\n", encoding="utf-8")
    for width in (3, 5):
        proof = workspace / f"proof-{width}"
        result = claim("prove", project, "--parameter", "WIDTH", str(width), "--engine", "pdr",
                       "--property", "p_identity", "--evidence-dir", proof, cwd=workspace)
        assert result["status"] == "PROVEN", result
        assert "Q3A_PDR_CERTIFICATE VERIFIED" in run(
            "verify-pdr", project, "--parameter", "WIDTH", str(width), "--property", "p_identity",
            "--evidence-dir", proof, cwd=workspace)

    function_project = project_from(workspace, "bits_function", """
module bits_function #(parameter logic [31:0] WIDTH = 3)
    (input logic clk, input logic [WIDTH-1:0] value, output logic [WIDTH-1:0] casted);
    function automatic logic [WIDTH-1:0] cast_to_signal_width(input logic [WIDTH-1:0] data);
        logic [WIDTH-1:0] local_value;
        begin
            local_value = data;
            cast_to_signal_width = $bits(local_value)'(data);
        end
    endfunction
    assign casted = cast_to_signal_width(value);
    p_identity: assert property (@(posedge clk) casted == value);
endmodule
""")
    function_project.write_text(
        function_project.read_text(encoding="utf-8") +
        "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n", encoding="utf-8")
    function_proof = workspace / "function-proof"
    result = claim("dev-prove-events", function_project, "--property", "p_identity",
                   "--output-dir", function_proof, cwd=workspace)
    assert result["status"] == "PROVEN", result
    assert claim("dev-verify-event-proof", function_project, "--property", "p_identity",
                 "--evidence-dir", function_proof, cwd=workspace)["status"] == "PROOF_REVALIDATED"


def signing_system_functions(cwd):
    root = cwd / "signing-system-functions"
    root.mkdir()
    rtl = """
module sign_relay(input logic [3:0] d, output logic [3:0] q);
    assign q = d;
endmodule
module sign_demo(input logic clk, input logic [3:0] a, b, input logic signed [7:0] distance,
                 output logic [7:0] extended,
                 zero_extended, sum, mixed, wrapped, shifted, output logic [3:0] relayed);
    localparam int LOWER = $signed(4'b1110);
    localparam logic signed [7:0] EXTENDED = $signed(4'b1100);
    localparam logic [7:0] ZERO_EXTENDED = $unsigned(-4'sd4);
    localparam logic [7:0] WRAPPED = $unsigned(4'hf + 4'd1);
    localparam logic [3:0] CONDITIONAL = 1'b0 ? $signed(4'd1 / 4'd0) : 4'd3;
    localparam logic signed [7:0] STATIC_SHIFT = $signed(4'hc) >>> 1;
    logic [1:LOWER] signed_range;
    logic [3:0] short_sum;
    logic sampled;
    logic [7:0] dynamic_signed, dynamic_unsigned, expected_signed, expected_unsigned;
    logic [7:0] logical_left, logical_right, expected_left;
    assign signed_range = a;
    assign short_sum = a + 4'd1;
    assign extended = $signed(a);
    assign zero_extended = $unsigned('1);
    assign sum = $unsigned(a) + $unsigned(b);
    assign mixed = $signed(a) + 8'd1;
    assign wrapped = $unsigned(a + 4'd1);
    assign shifted = $signed(a) >>> 4'd1;
    assign dynamic_signed = $signed(a) >>> distance;
    assign dynamic_unsigned = $unsigned(a) >>> distance;
    assign logical_left = $unsigned(a) << distance;
    assign logical_right = $unsigned(a) >> distance;
    always_comb begin
        expected_signed = {{4{a[3]}}, a};
        expected_unsigned = {4'b0, a};
        expected_left = {4'b0, a};
        if (distance[0]) begin
            expected_signed = {a[3], expected_signed[7:1]};
            expected_unsigned = expected_unsigned >> 1;
            expected_left = {expected_left[6:0], 1'b0};
        end
        if (distance[1]) begin
            expected_signed = {{2{a[3]}}, expected_signed[7:2]};
            expected_unsigned = expected_unsigned >> 2;
            expected_left = {expected_left[5:0], 2'b0};
        end
        if (distance[2]) begin
            expected_signed = {{4{a[3]}}, expected_signed[7:4]};
            expected_unsigned = expected_unsigned >> 4;
            expected_left = {expected_left[3:0], 4'b0};
        end
        if (|distance[7:3]) begin
            expected_signed = {8{a[3]}};
            expected_unsigned = 8'd0;
            expected_left = 8'd0;
        end
    end
    sign_relay child(.d($unsigned($signed(b) >>> 4'd1)), .q(relayed));
    always_ff @(posedge clk) sampled <= a[3];
    p_casts: assert property (@(posedge clk)
        extended == {{4{a[3]}}, a} && zero_extended == 8'd1 &&
        sum == {4'b0, a} + {4'b0, b} && mixed == {4'b0, a} + 8'd1 &&
        wrapped == {4'b0, short_sum} && shifted == {{5{a[3]}}, a[3:1]} &&
        relayed == {b[3], b[3:1]} && signed_range[-2] == a[0] &&
        LOWER == -2 && EXTENDED == -8'sd4 && ZERO_EXTENDED == 8'd12 && WRAPPED == 8'd0 &&
        CONDITIONAL == 4'd3 && STATIC_SHIFT == -8'sd2 &&
        dynamic_signed == expected_signed && dynamic_unsigned == expected_unsigned &&
        logical_left == expected_left && logical_right == expected_unsigned &&
        ($signed(a) < 4'sd0) == a[3] && !($unsigned($signed(a)) < 4'd0));
    c_carry: cover property (@(posedge clk) a == 4'hf && b == 4'h1 && sum == 8'd16 &&
        wrapped == 8'd0 && distance == -8'sd1 && dynamic_signed == 8'hff && dynamic_unsigned == 8'd0 &&
        logical_left == 8'd0 && logical_right == 8'd0);
    c_shift_bits: cover property (@(posedge clk)
        a == 4'hd && distance == 8'sd2 && logical_left == 8'h34 && logical_right == 8'h03);
endmodule
"""
    project = project_from(root, "sign_demo", rtl)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    proof = root / "proof"
    assert claim("dev-prove-events", project, "--property", "p_casts", "--output-dir", proof,
                 cwd=root)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_casts", "--evidence-dir", proof,
                 cwd=root)["status"] == "PROOF_REVALIDATED"
    for prop in ("c_carry", "c_shift_bits"):
        cover = root / prop
        assert claim("dev-check-events", project, "--property", prop, "--output-dir", cover,
                     "--frames", "1", cwd=root)["status"] == "COVERED"
        assert claim("dev-verify-events", project, "--property", prop, "--evidence-dir", cover,
                     cwd=root)["status"] == "REVALIDATED"
    source = root / "sign_demo.sv"
    for old, new, diagnostic in (
        ("$signed(a);", "$signed(a, b);", "requires exactly one argument"),
        (".d($unsigned($signed(b) >>> 4'd1))", ".d($unsigned('1))", "exact widths are required"),
    ):
        source.write_text(rtl.replace(old, new), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_casts",
                                   "--output-dir", root / "rejected"], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr
    source.write_text(rtl, encoding="utf-8")

    four = project_from(root, "sign_four", """
module sign_four(input logic clk, input logic [3:0] a);
    logic signed [7:0] extended;
    logic [7:0] zero_extended;
    always_ff @(posedge clk) begin
        extended <= $signed(a);
        zero_extended <= $unsigned($signed(a));
    end
    p_xz: assert property (@(posedge clk) 1'b1 |=>
        extended === {{4{$past(a[3])}}, $past(a)} && zero_extended === {4'b0, $past(a)});
    c_xz: cover property (@(posedge clk) (a === 4'bzx01) |=>
        (extended === 8'bzzzzzx01 && zero_extended === 8'b0000zx01));
endmodule
""")
    with four.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    for prop, expected in (("p_xz", "BOUNDED_PASS"), ("c_xz", "COVERED")):
        evidence = root / prop
        args = (four, "--property", prop, "--evidence-dir", evidence, "--steps", "1")
        assert claim("dev-prove-four-state", *args, cwd=root)["status"] == expected
        checked = claim("dev-verify-four-state", *args, cwd=root)
        if expected == "COVERED":
            assert checked["status"] == "COVERED" and checked["source_replayed"], checked
        else:
            assert checked["status"] == "REVALIDATED"
            assert "Q3A_PROOF_CHECK ACCEPTED" in run(
                "--check-drat", evidence / "query.cnf", evidence / "proof.q3adrat",
                "--model-sha256", checked["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
                cwd=root, executable=CHECKER)


def generate_local_arrays(cwd):
    root = cwd / "generate-local-arrays"
    root.mkdir()
    rtl = """
package lane_types;
    typedef enum logic [1:0] {READ = 2'b01, WRITE = 2'b10} mode_t;
endpackage
module lane_relay(input lane_types::mode_t modes[1:0], select_mode, input logic [3:0] lanes[1:0],
                  output logic [3:0] relayed[1:0]);
    assign relayed[1] = modes[1] == select_mode && select_mode == lane_types::WRITE ? lanes[1] : 4'h0;
    assign relayed[0] = modes[0] == lane_types::READ ? lanes[0] : 4'h0;
endmodule
module generated_arrays(input logic clk, en, input logic [3:0] a, b,
                        output logic [3:0] x, y, z);
    if (1) begin : outer
        logic [3:0] lanes[2];
        assign lanes[0] = a;
        assign lanes[1] = b;
        assign z = lanes[0];
        if (1) begin : inner
            localparam N = 2;
            lane_types::mode_t modes[N];
            lane_types::mode_t local_mode;
            logic [3:0] lanes[N], relayed[N];
            always_comb begin
                local_mode = en ? lane_types::WRITE : lane_types::READ;
            end
            assign modes[0] = local_mode;
            assign modes[1] = lane_types::READ;
            assign lanes[0] = b;
            assign lanes[1] = a;
            lane_relay relay(.modes, .lanes, .relayed, .select_mode(local_mode));
            assign x = relayed[0];
            assign y = relayed[1];
        end
    end
    logic sampled;
    always_ff @(posedge clk) sampled <= en;
    p_paths: assert property (@(posedge clk) x == (en ? b : 4'h0) && y == a && z == a);
    c_distinct: cover property (@(posedge clk) en && a == 4'h3 && b == 4'hc && x == b);
endmodule
"""
    def synthesis_project(name, source):
        project = project_from(root, name, source)
        with project.open("a", encoding="utf-8") as manifest:
            manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
        return project

    project = synthesis_project("generated_arrays", rtl)
    proof = root / "proof"
    assert claim("dev-prove-events", project, "--property", "p_paths", "--output-dir", proof,
                 cwd=root)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_paths", "--evidence-dir", proof,
                 cwd=root)["status"] == "PROOF_REVALIDATED"
    cover = root / "cover"
    assert claim("dev-check-events", project, "--property", "c_distinct", "--output-dir", cover,
                 "--frames", "1", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "c_distinct", "--evidence-dir", cover,
                 cwd=root)["status"] == "REVALIDATED"

    for name, old, replacement, diagnostic in (
        ("bad_enum", "assign modes[1] = lane_types::READ", "assign modes[1] = 2'b01",
         "enum assignment requires a value of the same enum type"),
        ("bad_proc_enum", "local_mode = en ? lane_types::WRITE : lane_types::READ",
         "local_mode = 2'b01", "enum assignment requires a value of the same enum type"),
        ("bad_shape", "logic [3:0] lanes[N], relayed[N]", "logic [3:0] lanes[N+1], relayed[N]",
         "requires a whole shape-compatible array"),
        ("bad_sibling", "assign z = lanes[0]", "assign z = relayed[0]",
         "relayed"),
    ):
        bad_rtl = rtl.replace(old, replacement).replace("module generated_arrays(", f"module {name}(")
        bad_project = synthesis_project(name, bad_rtl)
        rejected = subprocess.run([SOURCE, "dev-prove-events", bad_project, "--property", "p_paths",
                                   "--output-dir", root / name], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr


def four_state_generate_struct_arrays(cwd):
    workspace = cwd / "four-state-generate-struct-arrays"
    workspace.mkdir()
    source = """
package pmp_types;
    typedef enum logic [1:0] {OFF, TOR, NA4, NAPOT} mode_t;
    typedef struct packed {logic lock; mode_t mode; logic exec, write, read;} cfg_t;
endpackage
module pmp_arrays(input logic clk, input logic [1:0] selector,
    input logic [1:0] locks, input logic [2:0] low, high,
    output logic [5:0] first, second, lookup);
    import pmp_types::*;
    if (1) begin : g_pmp
        localparam N = 2;
        cfg_t entries[N];
        for (genvar i = 0; i < N; i++) begin : region
            assign entries[i].lock = locks[i];
            assign entries[i].exec = i == 0 ? low[2] : high[2];
            assign entries[i].write = i == 0 ? low[1] : high[1];
            assign entries[i].read = i == 0 ? low[0] : high[0];
            always_comb begin
                entries[i].mode = i == 0 ? TOR : NAPOT;
            end
        end
        assign first = entries[0];
        assign second = entries[1];
        assign lookup = entries[selector];
    end
    Layout_A: assert property (@(posedge clk)
        first === {locks[0], 2'b01, low} && second === {locks[1], 2'b11, high}
        && lookup === (selector === 2'd0 ? first : selector === 2'd1 ? second : 6'bx));
    Layout_C: cover property (@(posedge clk)
        locks === 2'b01 && low === 3'bxz1 && high === 3'bz0x
        && first === 6'b101xz1 && second === 6'b011z0x && selector === 2'b01
        && lookup === second);
endmodule
"""
    project = project_from(workspace, "pmp_arrays", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    proof = workspace / "proof"
    args = (project, "--property", "Layout_A", "--evidence-dir", proof, "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "BOUNDED_PASS"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "REVALIDATED"
    assert "Q3A_PROOF_CHECK ACCEPTED" in run(
        "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
        "--model-sha256", checked["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
        cwd=workspace, executable=CHECKER)
    args = (project, "--property", "Layout_C", "--evidence-dir", workspace / "cover", "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=workspace)["status"] == "COVERED"
    checked = claim("dev-verify-four-state", *args, cwd=workspace)
    assert checked["status"] == "COVERED" and checked["source_replayed"], checked
    (workspace / "pmp_arrays.sv").write_text(source.replace(
        "i == 0 ? TOR : NAPOT", "2'b01"), encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-prove-four-state", project, "--property", "Layout_A",
                               "--evidence-dir", workspace / "reject", "--steps", "1"], cwd=workspace,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "enum assignment" in rejected.stderr, rejected.stderr


def static_indexed_part_selects(cwd):
    workspace = cwd / "indexed-part-selects"
    workspace.mkdir()
    source = """
module select_relay(input logic [3:0] data, output logic [3:0] value);
    assign value = data;
endmodule
module shorthand_relay(input logic [3:0] short_data, output logic [3:0] short_value);
    assign short_value = short_data;
endmodule
module indexed_parts(input logic clk, input logic [3:0] short_data, input logic [15:0] down,
    input logic [0:15] up, input logic [-1:-8] negative_range,
    input logic [1:0][7:0] rows, input logic [3:0] runtime_index,
    output logic [2:0] from_up, from_down, from_negative, from_row,
    output logic [15:0] all_rows, output logic [7:0] copied, bridged, procedural,
    output logic [3:0] short_value);
    localparam int BASE = 2;
    localparam logic [7:0] CONSTANT = 8'hac;
    localparam logic [2:0] KNOWN_SLICE = CONSTANT[BASE * 2 +: 3];
    localparam logic [0:1][2:0] BASES = {3'd4, 3'd0};
    assign from_up = up[BASE + 1 +: 3];
    assign from_down = down[BASE * 3 -: 3];
    assign from_negative = negative_range[(1'b1 ? -5 : 1/0) +: 3];
    assign from_row = rows[1][BASES[0] +: 3];
    assign all_rows = rows[0 +: 2];
    for (genvar lane = 0; lane < 4; lane++) begin : g_copy
        localparam int STRIDE = BASE;
        assign copied[lane*STRIDE +: STRIDE] = down[lane*STRIDE +: STRIDE];
    end
    select_relay u_select(.data(up[0 +: 4]), .value(bridged[0 +: 4]));
    shorthand_relay u_short(.short_data, .short_value);
    assign bridged[7:4] = down[7 -: 4];
    always_comb begin
        procedural = 8'h00;
        procedural[6 -: 3] = up[2 +: 3];
    end
    logic sampled;
    always_ff @(posedge clk) sampled <= from_down[0];
    p_layout: assert property (@(posedge clk)
        from_up == up[3:5] && from_down == down[6:4] && from_negative == negative_range[-3:-5]
        && from_row == rows[1][6:4] && all_rows == rows && copied == down[7:0]
        && bridged == {down[7:4], up[0:3]} && procedural == {1'b0, up[2:4], 4'b0}
        && KNOWN_SLICE == 3'b010 && short_data == short_value);
    p_injected: assert property (@(posedge clk) !from_down[0]);
endmodule
"""
    project = project_from(workspace, "indexed_parts", source)
    manifest = project.read_text(encoding="utf-8")
    project.write_text(manifest + "option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n"
                       "option event_cnf compact-v1\n", encoding="utf-8")
    proof = workspace / "proof"
    assert claim("dev-prove-events", project, "--property", "p_layout", "--output-dir", proof,
                 cwd=workspace)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_layout", "--evidence-dir", proof,
                 cwd=workspace)["status"] == "PROOF_REVALIDATED"
    witness = workspace / "witness"
    assert claim("dev-check-events", project, "--property", "p_injected", "--output-dir", witness,
                 "--frames", "1", cwd=workspace)["status"] == "FAIL"
    assert claim("dev-verify-events", project, "--property", "p_injected", "--evidence-dir", witness,
                 cwd=workspace)["status"] == "REVALIDATED"
    rtl = workspace / "indexed_parts.sv"
    dynamic = source.replace("BASE + 1 +: 3", "runtime_index +: 3").replace(
        "from_up == up[3:5]", "(runtime_index > 13 || from_up == 3'(up >> (13 - runtime_index)))")
    rtl.write_text(dynamic, encoding="utf-8")
    dynamic_proof = workspace / "dynamic-proof"
    assert claim("dev-prove-events", project, "--property", "p_layout", "--output-dir", dynamic_proof,
                 cwd=workspace)["status"] == "PROVEN"
    assert claim("dev-verify-event-proof", project, "--property", "p_layout", "--evidence-dir", dynamic_proof,
                 cwd=workspace)["status"] == "PROOF_REVALIDATED"
    for index, diagnostic in (
        ("1 +: 0", "indexed part-select width must be 1.."),
        ("15 +: 3", "index is outside the declared packed range"),
        ("64'sh7fffffffffffffff +: 3", "exceeds the signed 64-bit index range"),
    ):
        rtl.write_text(source.replace("BASE + 1 +: 3", index), encoding="utf-8")
        rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_layout",
                                   "--output-dir", workspace / "invalid"], cwd=workspace,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode == 2 and diagnostic in rejected.stderr, rejected.stderr
    rtl.write_text(source.replace("input logic clk, input logic [3:0] short_data,",
                                  "input logic clk,"), encoding="utf-8")
    rejected = subprocess.run([SOURCE, "dev-prove-events", project, "--property", "p_layout",
                               "--output-dir", workspace / "invalid"], cwd=workspace,
                              capture_output=True, encoding="utf-8", timeout=60)
    assert rejected.returncode == 2 and "unresolved signal or constant 'short_data'" in rejected.stderr


def wide_packed_trace_replay(cwd):
    for width in (63, 64, 65, 128):
        name = f"wide_{width}"
        source = f"""
module {name}(input logic clk, input logic [{width - 1}:0] data,
    output logic [{width - 1}:0] result, stored);
    logic [{width - 2}:0] low;
    assign low = data[{width - 2}:0] + {width - 1}'d1;
    always_comb begin
        result[{width - 2}:0] = low;
        result[{width - 1}] = data[{width - 1}]
            ^ (data[{width - 2}:0] == {width - 1}'h{(1 << (width - 1)) - 1:x});
    end
    always_ff @(posedge clk) stored <= data + {width}'d1;
    p_reference: assert property (@(posedge clk) 1'b1 |=> stored == $past(result));
    p_witness: assert property (@(posedge clk) data == {width}'h{(1 << (width - 1)):x}
        |-> !result[{width - 1}]);
    p_safe: assert property (@(posedge clk) data == {width}'h{(1 << (width - 1)):x}
        |-> result[{width - 1}]);
    p_hit: cover property (@(posedge clk) data == {width}'h{(1 << (width - 1)):x}
        && result == {width}'h{(1 << (width - 1)) + 1:x});
endmodule
"""
        project = project_from(cwd, name, source)
        args = ("prove", project, "--engine", "bmc", "--property")
        result = claim(*args, "p_reference", "--frames", "3", cwd=cwd, code=1)
        assert result["status"] == "BOUNDED_PASS", result
        bundle = cwd / f"{name}-bundle"
        wave = cwd / f"{name}.vcd"
        result = claim(*args, "p_witness", "--frames", "2", "--vcd", wave,
                       "--bundle-dir", bundle, cwd=cwd)
        assert result["status"] == "BOUNDED_FAIL", result
        witness = bundle / "properties/p_witness"
        indexed = witness / "trace.q3atrace"
        assert indexed.read_bytes().startswith(b"Q3ATRC2\n" if width > 64 else b"Q3ATRC1\n")
        frames = json.loads((witness / "trace.json").read_text(encoding="utf-8"))["frames"]
        assert any(int(frame["signals"]["result"], 16) == (1 << (width - 1)) + 1 for frame in frames)
        assert f"b1{'0' * (width - 2)}1 " in wave.read_text(encoding="utf-8")
        assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
            "--verify-bundle", bundle, "--require-source-model", cwd=cwd)
        if width == 128:
            proof = cwd / "wide-pdr-proof"
            assert claim("prove", project, "--engine", "pdr", "--property", "p_safe",
                         "--evidence-dir", proof, cwd=cwd)["status"] == "PROVEN"
            assert "Q3A_PDR_CERTIFICATE VERIFIED" in run(
                "verify-pdr", project, "--property", "p_safe", "--evidence-dir", proof, cwd=cwd)
            model = (proof / "invariant.txt").read_text().splitlines()[1]
            assert "Q3A_PROOF_CHECK ACCEPTED" in run(
                "--check-drat", proof / "safety.cnf", proof / "safety.q3adrat",
                "--model-sha256", model, "--query-kind", "pdr-safety", cwd=cwd, executable=CHECKER)
            cover = cwd / "wide-pdr-cover"
            assert claim("prove", project, "--engine", "pdr", "--property", "p_hit",
                         "--evidence-dir", cwd / "wide-pdr-unused-proof", "--bundle-dir", cover,
                         cwd=cwd)["status"] == "COVERED"
            assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
                "--verify-bundle", cover, "--require-source-model", cwd=cwd)




def four_state_falling_edge(cwd):
    root = cwd / "four-state-falling-edge"
    root.mkdir()
    source = '''
module fall_leaf(input logic clock, rst_n, d, output logic q, a, b);
    always_ff @(negedge clock) q <= d;
    always_ff @(negedge clock or negedge rst_n) begin
        if (!rst_n) a <= 1'b0; else a <= d;
    end
    always @(negedge clock, negedge rst_n) begin
        if (!rst_n) b <= 1'b0; else b <= d;
    end
endmodule
module fall_top(input logic clk, rst_n, d, output logic q, a, b);
    fall_leaf u_leaf(clk, rst_n, d, q, a, b);
    property fall_hold;
        @(negedge clk) (d === 1'bz) |=> (q === 1'bz);
    endproperty
    p_hold: assert property (fall_hold);
    p_reset: assert property (@(negedge clk) !rst_n |=> (a === 1'b0 && b === 1'b0));
    if (1) begin : g_cover
        c_z: cover property (@(negedge clk) (d === 1'bz) |=> (q === 1'bz));
    end
endmodule
'''
    project = project_from(root, "fall_top", source)
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    model = claim("dev-lower-four-state", project, cwd=root)
    assert model["clocks"] == ["clk"] and model["four_state_sampling_edge"] == "negedge"
    flags = ("--steps", "1", "--assume-binary-async-reset")
    for prop in ("p_hold", "p_reset"):
        args = (project, "--property", prop, "--evidence-dir", root / prop, *flags)
        assert claim("dev-prove-four-state", *args, cwd=root)["status"] == "BOUNDED_PASS"
        assert claim("dev-verify-four-state", *args, cwd=root)["status"] == "REVALIDATED"
    wave = root / "fall.vcd"
    args = (project, "--property", "g_cover.c_z", "--evidence-dir", root / "cover", *flags)
    assert claim("dev-prove-four-state", *args, cwd=root)["status"] == "COVERED"
    replay = claim("dev-verify-four-state", *args, "--vcd", wave, cwd=root)
    assert replay["witness_revalidated"] and replay["trace"][1]["q"] == "z"
    assert all(sample["clk"] == "0" for sample in replay["trace"])
    assert "negative-edge samples" in wave.read_text(encoding="utf-8")

    for name, changed in (
        ("mixed_check", source.replace("@(negedge clk) !rst_n", "@(posedge clk) !rst_n")),
        ("mixed_process", source.replace("@(negedge clock) q", "@(posedge clock) q")),
    ):
        folder = root / name
        folder.mkdir()
        history_checks = """
    h_rise: assert property (@(posedge clk) 1'b1 |=> (d === $past(d)));
    h_fall: assert property (@(negedge clk) 1'b1 |=> (d === $past(d)));
"""
        mixed = project_from(folder, "fall_top", changed.replace(
            "    p_hold: assert property (fall_hold);", "    p_hold: assert property (fall_hold);" + history_checks))
        with mixed.open("a", encoding="utf-8") as manifest:
            manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
        lowered = claim("dev-lower-four-state", mixed, cwd=folder)
        assert lowered["four_state_sampling_edge"] == "mixed"
        assert {p["name"]: p["sampling_edge"] for p in lowered["properties"]}["p_reset"] == (
            "posedge" if name == "mixed_check" else "negedge")
        states = {e["target"]: e["sampling_edge"] for e in lowered["next_state_equations"]}
        assert states["u_leaf.__state_output.q"] == ("posedge" if name == "mixed_process" else "negedge")
        assert states["u_leaf.__state_output.a"] == states["u_leaf.__state_output.b"] == "negedge"
        assert {edge for target, edge in states.items() if target.startswith("__q3a_history_data_")} == {
            "posedge", "negedge"}

    replay_root = root / "mixed-stimulus"
    replay_root.mkdir()
    mixed_source = '''
module top(input logic clk, rst_n, d, output logic p, n);
    always_ff @(posedge clk) p <= d;
    always_ff @(negedge clk or negedge rst_n)
        if (!rst_n) n <= 1'b0; else n <= p;
    a_rise: assert property (@(posedge clk) 1'b1 |=> (p === $past(d)));
    a_fall: assert property (@(negedge clk) disable iff (!rst_n) 1'b1 |=> (n === $past(p)));
    known_p: assume property (@(negedge clk) !$isunknown(p));
    known_d_at_rise: assume property (@(posedge clk) !$isunknown(d));
    c_fall: cover property (@(negedge clk) (n === 1'b1) ##1 (n === 1'b0 && p === 1'b0));
    c_opposite_input: cover property (@(negedge clk) (d === 1'bx));
endmodule
'''
    mixed = project_from(replay_root, "top", mixed_source)
    with mixed.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    model = claim("dev-lower-four-state", mixed, cwd=replay_root)
    assert {e["target"]: e.get("async_reset") for e in model["next_state_equations"]}["n"] == "rst_n"
    inputs = [signal["name"] for signal in model["signals"] if signal["role"] == "input" and signal["name"] != "clk"]
    stimulus = replay_root / "stimulus.txt"
    rows = []
    for data, pulse in zip("1x1z0z1", "0000100"):
        row = {"d": data, "rst_n": "1", "__q3a_async_reset_between_rst_n": pulse}
        rows.append("".join(row[name] for name in inputs))
    stimulus.write_bytes(("Q3A_FOUR_STATE_STIMULUS_2\n" + "\n".join(rows) + "\n").encode())
    wave = replay_root / "mixed.vcd"
    args = (mixed, "--property", "c_fall", "--stimulus", stimulus, "--steps", "6",
            "--assume-binary-async-reset", "--check-assertions")
    covered = claim("dev-replay-four-state", *args, "--vcd", wave, cwd=replay_root)
    assert covered["status"] == "TRACE_COVERED" and covered["step_unit"] == "clock_edge"
    assert (covered["attempt_sample"], covered["match_sample"]) == (3, 5)
    assert covered["assertion_failures"] == 0
    checked = {a["name"]: a["checked_obligations"] for a in covered["assertions"]}
    assert checked == {"a_rise": 3, "a_fall": 1}
    vcd = wave.read_text(encoding="utf-8")
    assert "alternating positive and negative edge samples" in vcd
    clock_id = next(line.split()[3] for line in vcd.splitlines() if line.endswith(r"\clk $end"))
    assert [line[0] for line in vcd.splitlines() if line[1:] == clock_id] == list("1010101")
    assert claim("trace", "import-vcd", wave, cwd=replay_root)["four_state"]
    for prop in ("a_rise", "a_fall", "c_fall", "c_opposite_input"):
        evidence = replay_root / ("sat-" + prop)
        sat_args = (mixed, "--property", prop, "--evidence-dir", evidence,
                    "--steps", "6", "--assume-binary-async-reset")
        cover = prop.startswith("c_")
        proved = claim("dev-prove-four-state", *sat_args, cwd=replay_root)
        assert proved["status"] == ("COVERED" if cover else "BOUNDED_PASS")
        assert proved["step_unit"] == "clock_edge"
        verified = claim("dev-verify-four-state", *sat_args, cwd=replay_root)
        assert verified["status"] == ("COVERED" if cover else "REVALIDATED")
        if cover:
            assert verified["witness_revalidated"] and verified["match_sample"] % 2 == 1
            if prop == "c_opposite_input":
                assert verified["signals"]["d"] == "x"
    no_edge = claim("dev-prove-four-state", mixed, "--property", "a_fall",
                    "--evidence-dir", replay_root / "empty-edge", "--steps", "0",
                    "--assume-binary-async-reset", cwd=replay_root, code=2)
    assert no_edge["status"] == "REJECTED"
    rtl = replay_root / "top.sv"
    rtl.write_text(mixed_source.replace("(n === $past(p))", "(n !== $past(p))"), encoding="utf-8")
    failed = claim("dev-replay-four-state", *args, cwd=replay_root, code=1)
    assert failed["status"] == "TRACE_ASSERTION_FAILURE"
    assert failed["first_assertion_failure_sample"] == 3
    mutant_args = (mixed, "--property", "a_fall", "--evidence-dir", replay_root / "sat-mutant",
                   "--steps", "6", "--assume-binary-async-reset")
    assert claim("dev-prove-four-state", *mutant_args, "--save-witness", cwd=replay_root)["status"] == "COUNTEREXAMPLE"
    counterexample = claim("dev-verify-four-state", *mutant_args, cwd=replay_root)
    assert counterexample["status"] == "COUNTEREXAMPLE" and counterexample["witness_revalidated"]
    assert counterexample["failure_sample"] in (3, 5)
    rtl.write_text(mixed_source, encoding="utf-8")
    stimulus.write_bytes(stimulus.read_bytes().replace(b"STIMULUS_2", b"STIMULUS_1"))
    assert claim("dev-replay-four-state", *args, cwd=replay_root, code=2)["status"] == "REJECTED"

def extended_packed_width(cwd, width=4608):
    name = "extended_packed"
    project = project_from(cwd, name, f'''
module {name}(input logic clk, input logic [{width - 1}:0] d, output logic [{width - 1}:0] q);
    always_ff @(posedge clk) q <= d;
    p_hold: assert property (@(posedge clk) d[{width - 1}] |=> q[{width - 1}]);
    p_bad: assert property (@(posedge clk) d[{width - 1}] |=> !q[{width - 1}]);
endmodule
''')
    proof = cwd / "extended-packed-pdr"
    assert claim("prove", project, "--engine", "pdr", "--property", "p_hold",
                 "--evidence-dir", proof, cwd=cwd)["status"] == "PROVEN"
    assert "Q3A_PDR_CERTIFICATE VERIFIED" in run(
        "verify-pdr", project, "--property", "p_hold", "--evidence-dir", proof, cwd=cwd)
    bundle = cwd / "extended-packed-bundle"
    wave = cwd / "extended-packed.vcd"
    failed = claim("prove", project, "--engine", "bmc", "--property", "p_bad", "--frames", "1",
                   "--bundle-dir", bundle, "--vcd", wave, cwd=cwd)
    assert failed["status"] == "BOUNDED_FAIL"
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", bundle, "--require-source-model", cwd=cwd)
    trace = json.loads((bundle / "properties/p_bad/trace.json").read_text(encoding="utf-8"))
    assert any(int(frame["signals"]["q"], 16) >> (width - 1) == 1 for frame in trace["frames"])
    assert f"$var wire {width} " in wave.read_text(encoding="utf-8")

    name = "extended_four_state_packed"
    project = project_from(cwd, name, f'''
module {name}(input logic clk, input logic [{width - 1}:0] d, output logic [{width - 1}:0] q);
    always_ff @(posedge clk) q <= d;
    c_high: cover property (@(posedge clk) d[{width - 1} -: 2] === 2'bxz
                                      |=> q[{width - 1} -: 2] === 2'bxz);
endmodule
''')
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
    witness = cwd / "extended-packed-four"
    wave = cwd / "extended-packed-four.vcd"
    args = (project, "--property", "c_high", "--evidence-dir", witness, "--steps", "1")
    assert claim("dev-prove-four-state", *args, cwd=cwd)["status"] == "COVERED"
    replay = claim("dev-verify-four-state", *args, "--vcd", wave, cwd=cwd)
    assert replay["witness_revalidated"] and replay["trace"][1]["q"].startswith("xz")
    assert claim("trace", "import-vcd", wave, cwd=cwd)["four_state"]

    for width in (8192, 8193):
        name = f"packed_limit_{width}"
        project = project_from(cwd, name, f'''
module {name}(input logic [{width - 1}:0] d, output logic [{width - 1}:0] q);
    assign q = d;
endmodule
''')
        result = subprocess.run([SOURCE, "--elaborate-project", project], cwd=cwd,
                                capture_output=True, encoding="utf-8", timeout=60)
        if width == 8192:
            assert result.returncode == 0, result.stderr
        else:
            assert result.returncode != 0
            assert "8193 exceeds the 8192-bit packed profile limit" in result.stderr

def wide_equivalence_witness(cwd):
    def design(name, value):
        return project_from(cwd, name, f"""
module {name}(input logic clk, output logic [127:0] y);
    assign y = 128'h{value:x};
    p_model: assert property (@(posedge clk) 1'b1);
endmodule
""")

    high = 1 << 127
    reference = design("wide_reference", high)
    mutant = design("wide_mutant", 0)
    file = cwd / "wide-equivalence.q3e"
    file.write_text("Q3AFORMAL_EQUIVALENCE 1\nclock clk clk\noutput y y\ninitial independent\n",
                    encoding="utf-8")
    evidence = cwd / "wide-equivalence-evidence"
    result = claim("check-equivalence", reference, mutant, "--plan", file,
                   "--output-dir", evidence, cwd=cwd)
    assert result["status"] == "NOT_EQUIVALENT", result
    assert result["mismatches"][0]["reference_value"] == str(high), result
    assert result["mismatches"][0]["implementation_value"] == "0", result
    reopened = claim("verify-equivalence", reference, mutant, "--plan", file,
                     "--evidence-dir", evidence, cwd=cwd)
    assert reopened["status"] == "WITNESS_REVALIDATED", reopened


def wide_four_state_witnesses(cwd):
    for width in (65, 128):
        name = f"wide_four_state_{width}"
        xz = "xz" + "0" * (width - 2)
        zx = "zx" + "0" * (width - 2)
        project = project_from(cwd, name, f"""
module {name}(input logic clk, input logic [{width - 1}:0] data, idx,
    output logic [{width - 1}:0] captured, shifted, sum, quot,
    output logic selected_bit, output logic [1:0] last_pair);
    assign shifted = data << idx;
    assign selected_bit = data[idx];
    assign last_pair = data[idx -: 2];
    assign sum = data + {width}'d1;
    assign quot = {width}'d{(1 << 64) + 4} / {width}'d2;
    localparam logic [{width - 1}:0] DIVISOR = {width}'d{1 << 63};
    localparam logic [{width - 1}:0] DIVIDEND = {width}'d{(1 << 64) + 3};
    logic [3:0] table_bits;
    logic quotient_bit, remainder_bit;
    assign table_bits = 4'b1000;
    assign quotient_bit = table_bits[((DIVISOR * {width}'d2) + DIVISOR) / DIVISOR];
    assign remainder_bit = table_bits[DIVIDEND % DIVISOR];
    function automatic logic early_x(input logic gate);
        if (gate) return 1'b1;
        return 1'bz;
    endfunction
    logic return_x, return_z;
    assign return_x = early_x(data[{width - 1}]);
    assign return_z = early_x(data[{width - 2}]);
    task automatic early_task(input logic gate, output logic result);
         if (gate) begin
            result = 1'b1;
            return;
         end
         result = 1'bz;
    endtask
    logic task_x, task_z;
    always_comb begin
        early_task(data[{width - 1}], task_x);
        early_task(data[{width - 2}], task_z);
    end
    always_ff @(posedge clk) captured <= data;
    p_select: assert property (@(posedge clk)
        ((data === {width}'b{xz}) && (idx === {width}'d{width - 1}))
        |-> ((selected_bit === 1'bx) && (last_pair === 2'bxz)
             && (return_x === 1'bz) && (return_z === 1'bz)
             && (task_x === 1'bz) && (task_z === 1'bz)));
    p_arithmetic: assert property (@(posedge clk)
        (data === {width}'h{(1 << 64) - 1:x})
        |-> ((sum === {width}'h{1 << 64:x}) && (quot === {width}'h{(1 << 63) + 2:x})
             && (quotient_bit === 1'b1) && (remainder_bit === 1'b1)));
    c_high_bits: cover property (@(posedge clk)
        ((data === {width}'b{xz}) && (idx === {width}'h{1 << 64:x})
         && (shifted === {width}'d0) && (selected_bit === 1'bx))
        |=> ((captured === {width}'b{xz}) && (data === {width}'b{zx})
             && (idx === {width}'d{width - 1}) && (selected_bit === 1'bz)));
    p_injected: assert property (@(posedge clk)
        ((data === {width}'b{zx}) && (idx === {width}'d{width - 1}))
        |-> (selected_bit === 1'bx));
endmodule
""")
        with project.open("a", encoding="utf-8") as manifest:
            manifest.write("option profile Q3A-FOUR-STATE-DEVELOPMENT\n")
        for prop in ("p_select", "p_arithmetic"):
            proof = cwd / f"{name}-{prop}"
            args = (project, "--property", prop, "--evidence-dir", proof, "--steps", "1")
            assert claim("dev-prove-four-state", *args, cwd=cwd)["status"] == "BOUNDED_PASS"
            checked = claim("dev-verify-four-state", *args, cwd=cwd)
            assert checked["status"] == "REVALIDATED"
            assert "Q3A_PROOF_CHECK ACCEPTED" in run(
                "--check-drat", proof / "query.cnf", proof / "proof.q3adrat",
                "--model-sha256", checked["proof_model_sha256"], "--query-kind", "four-state-sampled-sva",
                cwd=cwd, executable=CHECKER)
        for prop, status in (("c_high_bits", "COVERED"), ("p_injected", "COUNTEREXAMPLE")):
            witness = cwd / f"{name}-{prop}"
            args = (project, "--property", prop, "--evidence-dir", witness, "--steps", "1")
            save = ("--save-witness",) if status == "COUNTEREXAMPLE" else ()
            assert claim("dev-prove-four-state", *args, *save, cwd=cwd)["status"] == status
            vcd = cwd / f"{name}-{prop}.vcd"
            reopened = claim("dev-verify-four-state", *args, "--vcd", vcd, cwd=cwd)
            assert reopened["status"] == status and reopened["source_replayed"], reopened
            values = vcd.read_text(encoding="utf-8")
            assert f"b{zx} " in values
            if prop == "c_high_bits":
                assert f"b{xz} " in values
            assert claim("trace", "import-vcd", vcd, cwd=cwd)["four_state"]




def package_automatic_functions(cwd):
    root = cwd / "package-functions"
    root.mkdir()
    project = project_from(root, "package_calls", """
module package_child import bus_ops::*; (
    input logic [7:0] stored, incoming, input logic [1:0] strobe,
    output logic [7:0] y);
    function automatic logic [7:0] invert(input logic [7:0] x);
        return 8'h00;
    endfunction
    assign y = apply_strb(stored, incoming, strobe);
endmodule

module package_calls import bus_ops::apply_strb; (
    input logic clk, input logic [7:0] stored, incoming, input logic [1:0] strobe,
    output logic [7:0] y);
    localparam int WIDTH = 3;
    package_child u(.stored(stored), .incoming(incoming), .strobe(strobe), .y(y));
    logic [7:0] explicit_result, reference;
    assign explicit_result = bus_ops::apply_strb(stored, incoming, strobe);
    assign reference = {strobe[1] ? ~incoming[7:4] : stored[7:4],
                        strobe[0] ? ~incoming[3:0] : stored[3:0]};
    p_safe: assert property (@(posedge clk)
        y == reference && explicit_result == reference && apply_strb(stored, incoming, strobe) == reference);
    p_mutation: assert property (@(posedge clk)
        strobe == 2'b0 |-> y == ~stored);
endmodule
""")
    (root / "base.sv").write_text("""
package words;
    parameter int WIDTH = 8;
    typedef logic [WIDTH-1:0] word_t;
endpackage
""", encoding="utf-8")
    (root / "ops.sv").write_text("""
package bus_ops;
    localparam int WIDTH = words::WIDTH;
    localparam logic [WIDTH-1:0] MASK = '1;
    function automatic words::word_t invert(input words::word_t data);
        return data ^ MASK;
    endfunction
    function automatic words::word_t apply_strb(
        input words::word_t stored, incoming, input logic [1:0] strobe);
        logic [WIDTH-1:0] patched, transformed;
        if (strobe == 2'b0) return stored;
        transformed = invert(incoming);
        patched = stored;
        if (strobe[0]) patched[3:0] = transformed[3:0];
        if (strobe[1]) patched[7:4] = transformed[7:4];
        return patched;
    endfunction
endpackage
""", encoding="utf-8")
    src = 'source systemverilog "package_calls.sv"'
    project.write_text(project.read_text(encoding="utf-8").replace(
        src, 'source systemverilog "base.sv"\nsource systemverilog "ops.sv"\n' + src), encoding="utf-8")
    proof = root / "proof"
    assert claim("prove", project, "--engine", "pdr", "--property", "p_safe",
                 "--evidence-dir", proof, cwd=root)["status"] == "PROVEN"
    assert "Q3A_PDR_CERTIFICATE VERIFIED" in run(
        "verify-pdr", project, "--property", "p_safe", "--evidence-dir", proof, cwd=root)
    model = (proof / "invariant.txt").read_text().splitlines()[1]
    assert "Q3A_PROOF_CHECK ACCEPTED" in run(
        "--check-drat", proof / "safety.cnf", proof / "safety.q3adrat",
        "--model-sha256", model, "--query-kind", "pdr-safety", cwd=root, executable=CHECKER)
    witness = root / "witness"
    assert claim("prove", project, "--engine", "bmc", "--property", "p_mutation", "--frames", "1",
                 "--bundle-dir", witness, cwd=root)["status"] == "BOUNDED_FAIL"
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", witness, "--require-source-model", cwd=root)

    for top, body, diagnostic in (
        ("package_function_capture", "return helper(value);", "unsupported function call 'pkg::helper'"),
        ("package_function_cycle", "return pkg::compute(value);",
         "recursive or excessively nested function call 'pkg::compute'"),
    ):
        bad = project_from(root, top, f"""
package pkg;
    function automatic logic compute(input logic value);
        {body}
    endfunction
endpackage
module {top} import pkg::compute; (input logic clk, data, output logic y);
    function automatic logic helper(input logic value);
        return value;
    endfunction
    assign y = compute(data);
    p_check: assert property (@(posedge clk) y == data);
endmodule
""")
        rejected = subprocess.run([SOURCE, "--lower-project", bad], cwd=root,
                                  capture_output=True, encoding="utf-8", timeout=60)
        assert rejected.returncode != 0 and diagnostic in rejected.stderr, rejected.stderr


def package_integral_constants(cwd):
    workspace = cwd / "integral-package-constants"
    workspace.mkdir()
    project = project_from(workspace, "package_constants", """
module package_child(input a_derived::payload_t data, output a_derived::payload_t result);
    localparam int unsigned WIDTH = 2;
    assign result = data ^ z_base::MASK;
endmodule

module package_constants import a_derived::DEFAULT_VALUE; (
    input logic clk, select, output a_derived::payload_t y);
    localparam int unsigned WIDTH = 3;
    z_base::payload_t driving_data;
    assign driving_data = select ? DEFAULT_VALUE : z_base::MASK;
    package_child u(.data(driving_data), .result(y));
    p_package: assert property (@(posedge clk)
        y == (select ? 66'h7 : 66'h0) &&
        DEFAULT_VALUE[64] && DEFAULT_VALUE[1:0] == 2'b11);
    p_mutation: assert property (@(posedge clk) select |-> y == 66'h0);
endmodule
""")
    (workspace / "base.sv").write_text("""
package z_base;
    parameter int unsigned WIDTH = 66, UPPER = WIDTH - 1;
    typedef logic [UPPER:0] payload_t;
    localparam payload_t MASK = 66'h10000000000000004;
endpackage
""", encoding="utf-8")
    (workspace / "derived.sv").write_text("""
package a_derived;
    localparam int unsigned WIDTH = z_base::WIDTH;
    typedef logic [WIDTH - 1:0] payload_t;
    localparam payload_t DEFAULT_VALUE = z_base::MASK ^ 66'h7;
endpackage
""", encoding="utf-8")
    src = 'source systemverilog "package_constants.sv"'
    contents = project.read_text(encoding="utf-8")
    project.write_text(contents.replace(src, 'source systemverilog "base.sv"\n'
        'source systemverilog "derived.sv"\n' + src), encoding="utf-8")
    args = ("prove", project, "--engine", "bmc", "--property")
    assert claim(*args, "p_package", "--frames", "2", cwd=workspace, code=1)["status"] == "BOUNDED_PASS"
    proof = workspace / "package-proof"
    assert claim("prove", project, "--engine", "pdr", "--property", "p_package",
                 "--evidence-dir", proof, cwd=workspace)["status"] == "PROVEN"
    assert "Q3A_PDR_CERTIFICATE VERIFIED" in run(
        "verify-pdr", project, "--property", "p_package", "--evidence-dir", proof, cwd=workspace)
    model = (proof / "invariant.txt").read_text().splitlines()[1]
    assert "Q3A_PROOF_CHECK ACCEPTED" in run(
        "--check-drat", proof / "safety.cnf", proof / "safety.q3adrat",
        "--model-sha256", model, "--query-kind", "pdr-safety", cwd=workspace, executable=CHECKER)
    witness = workspace / "package-witness"
    assert claim(*args, "p_mutation", "--frames", "2", "--bundle-dir", witness,
                 cwd=workspace)["status"] == "BOUNDED_FAIL"
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", witness, "--require-source-model", cwd=workspace)

    for name, declaration, diagnostic in (
        ("package_scope_capture", "typedef logic [WIDTH:0] t;",
         "package constant expression references unresolved member 'pkg::WIDTH'"),
        ("package_duplicate_constant", "localparam int A = 1, A = 2;",
         "duplicate package member 'pkg::A'"),
        ("package_unknown_qualified", "localparam int A = pkg::MISSING;",
         "unknown package constant 'pkg::MISSING'"),
    ):
        invalid = project_from(workspace, name, f"""
package pkg;
    {declaration}
endpackage
module {name}(input logic clk, output logic y);
    localparam int WIDTH = 3;
    assign y = 1'b1;
    p_check: assert property (@(posedge clk) y);
endmodule
""")
        bad = subprocess.run([SOURCE, "--parse-project", invalid], cwd=workspace,
                             capture_output=True, encoding="utf-8", timeout=60)
        assert bad.returncode == 1 and diagnostic in bad.stderr, bad.stderr


def wide_parameters_and_enum_encodings(cwd):
    workspace = cwd / "wide-typed-constants"
    workspace.mkdir()
    project = project_from(workspace, "typed_constants", """
module leaf #(parameter logic [127:0] BIAS = 128'd0)(input logic d, output logic [127:0] y);
    localparam logic [127:0] ADDED = BIAS + 128'd1;
    assign y = d ? ADDED : BIAS;
endmodule

module typed_constants import constants::AFTER_CARRY; (
    input logic clk, d, output logic [127:0] y, generated, output logic [31:0] fragment,
    output constants::state_t state);
    localparam logic [127:0] SHIFTED = AFTER_CARRY << 32;
    localparam logic signed [95:0] MINUS_ONE = -96'sd1;
    localparam logic signed [127:0] EXTENDED = MINUS_ONE;
    localparam logic [31:0] PART = SHIFTED[127:96];
    localparam logic [127:0] CONCAT = {PART, 96'd1};
    localparam logic [127:0] SMALL_DIMENSION = 128'd3;
    localparam logic [8191:0] MAX_WIDTH = 8192'd1 << 8191;
    logic [SMALL_DIMENSION:0] local_bits;
    assign local_bits = 4'hb;
    assign fragment = SHIFTED[127:96];
    leaf #(.BIAS(SHIFTED)) u(.d(d), .y(y));
    assign state = d ? AFTER_CARRY : constants::BEFORE_CARRY;
    generate
        if (PART == 32'd1) begin : chosen
            localparam logic [127:0] BLOCK_VALUE = CONCAT + 128'd2;
            assign generated = BLOCK_VALUE;
        end else begin : wrong
            assign generated = '0;
        end
    endgenerate
    p_constants: assert property (@(posedge clk)
        y == (d ? 128'h00000001000000000000000000000001 : 128'h00000001000000000000000000000000)
        && generated == 128'h00000001000000000000000000000003
        && fragment == 32'd1 && local_bits == 4'hb && EXTENDED == 128'hffffffffffffffffffffffffffffffff
        && local_bits[(SHIFTED >> 96) + 128'd1] == 1'b0
        && local_bits[(SHIFTED >> 96) | 128'd2] == 1'b1
        && MAX_WIDTH[8191:8191] == 1'b1
        && state == (d ? 128'h00000000000000010000000000000000 : 128'h0000000000000000ffffffffffffffff));
    p_injected: assert property (@(posedge clk) !y[96]);
endmodule
""")
    (workspace / "constants.sv").write_text("""
package constants;
    typedef enum logic [127:0] {
        BEFORE_CARRY = 128'h0000000000000000ffffffffffffffff,
        AFTER_CARRY,
        HIGH_ENCODING = AFTER_CARRY << 1
    } state_t;
endpackage
""", encoding="utf-8")
    source = project.read_text(encoding="utf-8")
    project.write_text(source.replace('source systemverilog "typed_constants.sv"',
        'source systemverilog "constants.sv"\nsource systemverilog "typed_constants.sv"'), encoding="utf-8")
    args = ("prove", project, "--engine", "bmc", "--property")
    assert claim(*args, "p_constants", "--frames", "2", cwd=workspace,
                 code=1)["status"] == "BOUNDED_PASS"
    witness = workspace / "wide-constant-witness"
    assert claim(*args, "p_injected", "--frames", "2", "--bundle-dir", witness,
                 cwd=workspace)["status"] == "BOUNDED_FAIL"
    assert "Q3A_BUNDLE_STATUS REVALIDATED" in run(
        "--verify-bundle", witness, "--require-source-model", cwd=workspace)

    invalid = (
        ("wide_enum_overflow", "typedef enum logic [64:0] { MAX = 65'h1ffffffffffffffff, WRAP } t;",
         "overflows its enum base type"),
        ("wide_enum_duplicate", "typedef enum logic [64:0] { A = 65'h10000000000000000, B = A } t;",
         "duplicates another encoding"),
        ("wide_dimension_overflow", "localparam logic [127:0] DIM = 128'h10000000000000000; logic [DIM:0] v;",
         "constant exceeds the signed 64-bit index or dimension range"),
    )
    for name, decl, diagnostic in invalid:
        bad = project_from(workspace, name, f"""
module {name}(input logic clk, output logic y);
    {decl}
    assign y = 1'b1;
    p_check: assert property (@(posedge clk) y);
endmodule
""")
        result = subprocess.run([SOURCE, "prove", bad, "--engine", "bmc", "--property", "p_check", "--frames", "2"],
            cwd=workspace, capture_output=True, encoding="utf-8", timeout=60)
        assert result.returncode == 2 and diagnostic in result.stderr, result.stderr


def sampled_sequence_trigger(cwd):
    root = cwd / "sampled-sequence-trigger"
    root.mkdir()
    project = project_from(root, "sampled_sequence_trigger", '''
module sampled_sequence_trigger(input logic clk, aux_clk, a, b, output logic anchor);
    always_ff @(posedge clk) anchor <= a;
    sequence m; @(posedge clk) a ##1 b; endsequence
    sequence m_history; @(posedge clk) $past(a) && b; endsequence
    p_source_history: assert property (@(posedge clk) m_history.triggered == ($past(a) && b));
    sequence m_explicit; @(posedge clk) $past(a, 1,, @(negedge aux_clk)) && b; endsequence
    p_explicit: assert property (@(posedge clk)
        m_explicit.triggered == ($past(a, 1,, @(negedge aux_clk)) && b));
    stable_first: cover property (@(posedge clk) $stable(m.triggered));
    p_history: assert property (@(posedge clk) $past(m.triggered) == ($past(b) && $past(a, 2)));
endmodule
''')
    with project.open("a", encoding="utf-8") as manifest:
        manifest.write("option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n")
    for name in ("p_history", "p_source_history", "p_explicit"):
        proof = root / name
        assert claim("dev-prove-events", project, "--property", name, "--output-dir", proof,
                     cwd=root)["status"] == "PROVEN"
        assert claim("dev-verify-event-proof", project, "--property", name, "--evidence-dir", proof,
                     cwd=root)["status"] == "PROOF_REVALIDATED"
    evidence = root / "initial"
    assert claim("dev-check-events", project, "--property", "stable_first", "--output-dir", evidence,
                 "--frames", "0", cwd=root)["status"] == "COVERED"
    assert claim("dev-verify-events", project, "--property", "stable_first", "--evidence-dir", evidence,
                 cwd=root)["status"] == "REVALIDATED"
    rtl = project.with_suffix(".sv")
    source = rtl.read_text(encoding="utf-8")
    rtl.write_text(source.replace("$stable(m.triggered)", "$stable(m.matched)"), encoding="utf-8")
    diagnostic = subprocess.run([SOURCE, "properties", project, "--json"], cwd=root, capture_output=True,
                                encoding="utf-8", timeout=60)
    assert diagnostic.returncode == 2 and ".matched is illegal in sampled-value functions" in diagnostic.stderr


def report_2412_expression_and_diagnostics(cwd):
    root = cwd / "report-2412-frontend"
    root.mkdir()
    project = root / "selector.q3a"
    rtl = root / "selector.sv"
    library = root / "library.sv"
    project.write_text(
        'Q3AFORMAL_PROJECT 2\ntop selector\nsource systemverilog "selector.sv"\n'
        'source systemverilog "library.sv"\noption profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT\n',
        encoding="utf-8")
    design = """module selector(input logic clk, input logic [3:0] a, b);
  function automatic logic [7:4] pick(input logic [3:0] value);
    pick = value;
  endfunction
  localparam logic [1:0] K = {2'b01, 2'b11}[2:1];
  logic [2:0] cat, rep, fun;
  logic [3:0] child_y;
  assign cat = {a,b}[4:2];
  assign rep = {2{a}}[6:4];
  assign fun = pick(a)[7:5];
  passthrough child(.d({a,b}[5:2]), .q(child_y));
  a_value: assert property (@(posedge clk)
    cat == {a[0], b[3:2]} && rep == a[2:0] && fun == a[3:1] &&
    K == 2'b11 && child_y == {a[1:0], b[3:2]});
endmodule
"""
    supported = "module passthrough(input logic [3:0] d, output logic [3:0] q); assign q=d; endmodule\n"
    ignored = "module library_only; real simulation_voltage; endmodule\n"
    rtl.write_text(design, encoding="utf-8")
    library.write_text(supported + ignored, encoding="utf-8")
    result = subprocess.run([SOURCE, "properties", project, "--json"], cwd=root,
                            capture_output=True, encoding="utf-8", timeout=60)
    assert result.returncode == 0, result.stderr
    assert result.stderr.count("Q3A_UNUSED_MODULE_WARNING") == 1, result.stderr
    assert "library.sv:2:" in result.stderr and "unused module 'library_only'" in result.stderr
    bounded = claim("dev-check-events", project, "--output-dir", root / "bounded", "--property", "a_value",
                    "--frames", "4", cwd=root, code=1)
    assert bounded["bounded_status"] == "BOUNDED_PASS", bounded

    rtl.write_text(design.replace("  logic [2:0]", "  library_only u();\n  logic [2:0]"), encoding="utf-8")
    used = claim("properties", project, "--json", cwd=root, code=2)
    assert used["status"] == "UNSUPPORTED" and used["diagnostics"][0]["location"]["line"] == 2, used

    rtl.write_text(design.replace("{a,b}[4:2]", "{a,b}[8:6]"), encoding="utf-8")
    invalid = claim("properties", project, "--json", cwd=root, code=2)
    diagnostic = invalid["diagnostics"][0]
    assert diagnostic["location"]["line"] == 8, invalid
    assert any(text in diagnostic["message"] for text in ("range", "bounds")), invalid

    rtl.write_text(design.replace("{a,b}[4:2]", "{a,b}[4:]").replace("pick(a)[7:5]", "pick(a)[7:]"),
                   encoding="utf-8")
    library.write_text(supported + "module library_only; real ; endmodule\n", encoding="utf-8")
    invalid = claim("properties", project, "--json", cwd=root, code=2)
    diagnostics = [(Path(item["location"]["file"]).name, item["location"]["line"])
                   for item in invalid["diagnostics"]]
    assert invalid["status"] == "SETUP_ERROR", invalid
    assert diagnostics == [("selector.sv", 8), ("selector.sv", 10), ("library.sv", 2)], invalid

with tempfile.TemporaryDirectory(prefix="q3a-unix-Đồng-") as scratch:
    root = Path(scratch)
    assert len(claim("--version", cwd=root)["build_id"]) == 64
    baseline(root)
    report_2412_expression_and_diagnostics(root)
    subsystem(root)
    extended(root)
    async_reset_event_edges(root)
    asynchronous_set_reset_priority(root)
    event_compound_clock_and_reset(root)
    report_2412_clock_memory_and_inspection(root)
    report_2412_symbolic_memory(root)
    interruption_record_diagnostics(root)
    asynchronous_reset_initial_contract(root)
    hierarchical_event_edges(root)
    non_ansi_port_projects(root)
    synthesis_nba_delays(root)
    unpacked_event_memory(root)
    explicit_synthesis_sensitivity(root)
    packed_replications(root)
    open_output_connections(root)
    implicit_wires_in_synthesis(root)
    cases_without_default(root)
    mixed_packed_slice_drivers(root)
    dynamic_packed_bit_reads(root)
    concatenated_child_outputs(root)
    level_derived_clock_events(root)
    bidirectional_event_pins(root)
    multidimensional_packed_vectors(root)
    packed_arrays_of_structs(root)
    static_generate_events(root)
    static_exponentiation(root)
    split_comb_drivers(root)
    enum_array_default_width(root)
    runtime_exact_case_labels(root)
    static_enum_casts(root)
    static_packed_casts(root)
    unsized_based_literals(root)
    four_state_unsized_based_literals(root)
    four_state_dpi_stubs(root)
    four_state_generated_hierarchy_checks(root)
    event_hierarchical_packed_reads(root)
    four_state_hierarchical_continuous_reads(root)
    four_state_hierarchical_procedural_reads(root)
    four_state_generated_macro_statements(root)
    four_state_indexed_hierarchical_ports(root)
    packed_string_literals(root)
    generate_scoped_types(root)
    runtime_multiplication(root)
    procedural_loop_constant_branches(root)
    generated_index_bit_selections(root)
    zero_replication_operand(root)
    integral_inside_membership(root)
    static_size_casts(root)
    runtime_struct_patterns(root)
    generated_procedural_drivers(root)
    generate_local_arrays(root)
    four_state_generate_struct_arrays(root)
    signing_system_functions(root)
    dynamic_packed_writes(root)
    undriven_packed_projection(root)
    compact_event_certificates(root)
    event_k_induction(root)
    event_proof_portfolio(root)
    declaration_initializers(root)
    event_pdr_invariant_seed(root)
    incremental_event_bmc(root)
    product_comb_unpacked_arrays(root)
    development_profile_diagnostics(root)
    canonical_parity_certificates(root)
    specialized_safety_certificates(root)
    compact_long_event_window(root)
    compact_long_cover_monitor(root)
    packed_aliases(root)
    reject_bad_packed_alias(root)
    procedural_for(root)
    reject_invalid_procedural_for(root)
    reused_procedural_counters(root)
    unsigned_procedural_counters(root)
    procedural_compound_assignments(root)
    procedural_array_patterns(root)
    whole_unpacked_array_assignments(root)
    legacy_always_and_case_qualifiers(root)
    procedural_locals(root)
    partially_assigned_local(root)
    reject_invalid_procedural_local(root)
    enum_state_machine(root)
    signed_and_default_enum(root)
    reject_invalid_enum(root)
    package_packed_types(root)
    packed_struct_fields(root)
    reject_invalid_packed_struct(root)
    automatic_functions(root)
    reject_unsupported_functions(root)
    automatic_tasks(root)
    concatenated_procedural_destinations(root)
    task_module_effects(root)
    reject_unsupported_tasks(root)
    package_enums_across_ports(root)
    reject_mismatched_enum_ports(root)
    nested_packed_struct_hierarchy(root)
    enum_fields_in_packed_structs(root)
    packed_constant_patterns(root)
    unpacked_array_ports(root)
    automatic_function_typed_inputs(root)
    automatic_task_typed_arguments(root)
    fixed_array_foreach(root)
    fixed_loop_jumps(root)
    compact_symbolic_loop_jumps(root)
    for encoding in ("compact-v4", "compact-v5"):
        dynamic_packed_reads_in_early_exit_loops(root, encoding)
    checked_packed_reads(root)
    packed_streaming(root)
    generate_local_functions(root)
    constant_division_remainder(root)
    packed_array_constant_patterns(root)
    large_constant_array_lookup(root)
    level_sensitive_storage(root)
    indexed_level_sensitive_storage(root)
    derived_gated_clock(root)
    generated_packed_driver_dependencies(root)
    conditional_macro_replacement(root)
    asynchronous_sva_disable(root)
    generated_sva_checks(root)
    sampled_sequence_trigger(root)
    static_startup_assertions(root)
    named_startup_programs(root)
    fixed_array_queries(root)
    event_aligned_select_in_combinational_array(root)
    generated_integer_signals(root)
    leading_sva_delays(root)
    four_state_unknown_detection(root)
    four_state_single_sample_disable(root)
    four_state_two_sample_disable(root)
    four_state_post_clock_disable(root)
    four_state_post_clock_leading_delay_disable(root)
    four_state_leading_delay_disable(root)
    four_state_generated_packed_scopes(root)
    four_state_named_cast_and_split_drivers(root)
    four_state_struct_input_and_display(root)
    four_state_binary_async_reset(root)
    four_state_falling_edge(root)
    four_state_dynamic_array_element_writes(root)
    four_state_large_unpacked_arrays(root)
    four_state_generated_array_reset(root)
    four_state_dynamic_bit_writes(root)
    four_state_unused_clock_tap(root)
    four_state_sample_cone(root)
    four_state_fixed_inputs(root)
    four_state_extended_sample_bound(root)
    enum_typed_parameters(root)
    packed_type_width_queries(root)
    report_3012(root)
    unpacked_element_width_queries(root)
    packed_expression_width_queries(root)
    static_indexed_part_selects(root)
    wide_packed_trace_replay(root)
    extended_packed_width(root)
    wide_equivalence_witness(root)
    wide_four_state_witnesses(root)
    wide_parameters_and_enum_encodings(root)
    package_integral_constants(root)
    package_automatic_functions(root)
print("Unix CLI proof, DRAT, replay, HTML, limits frozen subsystem workloads and extended profiles passed.")
