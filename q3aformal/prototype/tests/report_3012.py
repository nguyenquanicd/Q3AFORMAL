"""Report 3012: verify every XOR-chain variant and fixed-array width queries."""

import argparse
import json
from pathlib import Path
import subprocess


FIXTURES = Path(__file__).with_name("report_3012")
VARIANTS = (
    "A_procedural_loop_index", "B_genvar_index", "C_constant_index",
    "D_literal_width", "E_bits_of_packed", "F_bits_of_array_type", "G_packed_2d_element",
)


def verify(executable, directory, sources, prop, profile, parameters=()):
    directory.mkdir(parents=True)
    project = ["Q3AFORMAL_PROJECT 2", "top top"]
    for name, text in sources.items():
        (directory / name).write_text(text, encoding="utf-8")
        project.append(f'source systemverilog "{name}"')
    project.append(f"option profile {profile}")
    project.extend(parameters)
    (directory / "project.q3a").write_text("\n".join(project) + "\n", encoding="utf-8")

    def run(*args):
        result = subprocess.run([executable, *args], cwd=directory, encoding="utf-8",
                                capture_output=True, timeout=90)
        if result.returncode:
            raise AssertionError(f"{directory} {args}\n{result.stdout}\n{result.stderr}")
        return result.stdout

    common = ["project.q3a", "--property", prop]
    if profile == "Q3A-P0-R0.10":
        proof = ["prove", "project.q3a", "--engine", "pdr", "--property", prop, "--evidence-dir", "evidence"]
        check = ["verify-pdr", *common, "--evidence-dir", "evidence"]
        marker = "Q3A_PDR_CERTIFICATE VERIFIED"
    else:
        prefix = "dev-" if profile.endswith("-DEVELOPMENT") else ""
        proof = [prefix + "prove-events", *common, "--output-dir", "evidence"]
        check = [prefix + "verify-event-proof", *common, "--evidence-dir", "evidence"]
        marker = "PROOF_REVALIDATED"

    elaborated = json.loads(run("--elaborate-project", "project.q3a", "--json"))
    assert elaborated["status"] == "ELABORATED", elaborated
    proven = json.loads(run(*proof, "--max-depth", "8", "--timeout-ms", "60000"))
    assert proven["status"] == "PROVEN", proven
    certificate = run(*check)
    assert marker in certificate, certificate
    print(f"{directory.parent.name} / {directory.name}: ELABORATED, PROVEN, certificate verified", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--development", action="store_true")
    args = parser.parse_args()
    exe = args.executable.resolve()
    event = "Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT" if args.development else "Q3A-EVENT-MASK-R18"
    top = (FIXTURES / "top.sv").read_text(encoding="utf-8")
    for variant in VARIANTS:
        rtl = (FIXTURES / f"dut_{variant}.sv").read_text(encoding="utf-8")
        root = args.output / variant
        verify(exe, root / "async", {"dut.sv": rtl, "top.sv": top}, "u_chk.p_xor", event)
        sync = rtl.replace("always_ff @(posedge clk or negedge rst_n)", "always_ff @(posedge clk)")
        checker = top.replace(" disable iff (!rst_n)", "")
        assert sync != rtl and checker != top, variant
        verify(exe, root / "sync", {"dut.sv": sync, "top.sv": checker}, "u_chk.p_xor", "Q3A-P0-R0.10")

    widths = (FIXTURES / "widths.sv").read_text(encoding="utf-8")
    for profile in (event, "Q3A-P0-R0.10"):
        for width in (5, 9):
            verify(exe, args.output / profile / f"width-{width}", {"widths.sv": widths},
                   "p_widths", profile, [f"parameter W {width}"])


if __name__ == "__main__":
    main()
