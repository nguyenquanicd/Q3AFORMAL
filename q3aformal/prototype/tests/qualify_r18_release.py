"""Run the release-profile RTL and event regressions against an installed package."""

import json
from pathlib import Path
import subprocess
import sys

PROFILE = "Q3A-EVENT-MASK-R18"
DEVELOPMENT = "Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT"
COMMANDS = ("check-events", "prove-events", "verify-events", "verify-event-proof")


def release_commands(text):
    for command in COMMANDS:
        text = text.replace("dev-" + command, command)
    return text.replace(DEVELOPMENT, PROFILE)


def main():
    installed, output = (Path(path).resolve() for path in sys.argv[1:3])
    expected_version = sys.argv[3] if len(sys.argv) == 4 else "r18.1"
    base = installed / "prototype/bin"
    suffix = ".exe" if sys.platform == "win32" else ""
    source = base / f"q3aformal-sourcecheck{suffix}"
    proofcheck = base / f"q3aformal-proofcheck{suffix}"
    identity = json.loads(subprocess.check_output([source, "--version"], text=True, timeout=20))
    assert identity["version"] == expected_version
    assert identity["source_dirty"] is False and "Q3A_ENABLE_DEVELOPMENT_" not in identity["build_configuration"]

    # Reuse the package probe implementation while routing its synthesis
    # profile through the release commands.
    probes = Path(__file__).with_name("qualify_rtl_package.py")
    sys.argv = [str(probes), str(installed), str(output / "rtl")]
    env = {"__name__": "__main__", "__file__": str(probes)}
    exec(compile(release_commands(probes.read_text(encoding="utf-8")), str(probes), "exec"), env)

    suite = Path(__file__).with_name("test_linux_cli.py")
    definitions, marker, _ = suite.read_text(encoding="utf-8").partition("\nwith tempfile.TemporaryDirectory(")
    assert marker
    env = {"__name__": "r18_release_focused", "__file__": str(suite)}
    sys.argv = [str(suite), str(source), str(proofcheck)]
    exec(compile(release_commands(definitions), str(suite), "exec"), env)
    focused = output / "focused"
    focused.mkdir()
    cases = (
        "event_aligned_select_in_combinational_array",
        "product_comb_unpacked_arrays",
        "declaration_initializers",
        "event_proof_portfolio",
        "event_pdr_invariant_seed",
        "incremental_event_bmc",
    )
    if expected_version != "r18.1":
        cases += (
            "asynchronous_set_reset_priority",
            "report_2412_clock_memory_and_inspection",
            "report_2412_expression_and_diagnostics",
        )
    if expected_version not in ("r18.1", "r18.2", "r18.3", "r18.4"):
        cases += ("report_3012", "unpacked_element_width_queries")
    for name in cases:
        env[name](focused)
        print(f"{name}: PASS", flush=True)


if __name__ == "__main__":
    main()
