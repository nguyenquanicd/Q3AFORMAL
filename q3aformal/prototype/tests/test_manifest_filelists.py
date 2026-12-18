"""Check ordered .f ingestion, path confinement, and offline bundle replay."""

from pathlib import Path
import argparse
import json
import subprocess
import tempfile


HEADER = 'Q3AFORMAL_PROJECT 2\ntop top\nsource_root "../shared"\n'


def check(tool, root):
    project = root / "project"
    shared = root / "shared"

    def write(path, content):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")
        return path

    def run(*args, error=None):
        result = subprocess.run([tool, *args], cwd=root, capture_output=True, encoding="utf-8", timeout=30)
        if error is None:
            assert result.returncode == 0, (args, result.stdout, result.stderr)
        else:
            assert result.returncode != 0 and error in result.stderr, (args, result.stdout, result.stderr)
        return result.stdout

    list_text = ('\ufeff# ordered RTL\n+incdir+"../inc dir"+../../shared/inc\n'
                 '+define+WIDTH="(1 + 1)"+ENABLE\n-F nested/types.f\n'
                 '-f root-extra.f\n/* comment */ "../rtl/top file.sv" // last\n')
    main_list = write(project / "lists/root.f", list_text)
    nested_list = write(project / "lists/nested/types.f", "../../rtl/type_pkg.sv\n")
    root_list = write(project / "lists/root-extra.f", "../shared/pass.sv\n")
    manifest = write(project / "top.q3a", HEADER + 'filelist "lists/root.f"\n')
    write(project / "rtl/type_pkg.sv", "package type_pkg; typedef logic [1:0] data_t; endpackage\n")
    write(project / "inc dir/config.svh", "`define LOCAL_OK\n")
    write(shared / "inc/config.svh", "`define EXTERNAL_HEADER_SELECTED\n")
    write(shared / "inc/leaf_config.svh", "`define LEAF_OK\n")
    write(shared / "pass.sv", """`include "leaf_config.svh"
module pass(input logic [`WIDTH-1:0] d, output logic [`WIDTH-1:0] q);
  `ifdef LEAF_OK
    assign q = d;
  `else
    assign q = ~d;
  `endif
endmodule
""")
    write(project / "rtl/top file.sv", """`include "config.svh"
module top(input logic clk, input type_pkg::data_t data, output type_pkg::data_t q);
  `ifdef LOCAL_OK
  `ifdef ENABLE
    pass u_pass(.d(data), .q(q));
  `endif
  `else
    assign q = ~data;
  `endif
  ordered: assert property (@(posedge clk) q == data);
  observed: cover property (@(posedge clk) q == 2'b01);
endmodule
""")
    ordered = write(project / "ordered.q3a", HEADER + '''define WIDTH (1 + 1)
define ENABLE 1
include_dir "inc dir"
include_dir "q3a_external/0/inc"
source systemverilog "rtl/type_pkg.sv"
source systemverilog "../shared/pass.sv"
source systemverilog "rtl/top file.sv"
''')
    assert run("--lower-project", manifest) == run("--lower-project", ordered)
    proof = root / "proof"
    prove = json.loads(run("prove", manifest, "--engine", "pdr", "--property", "ordered", "--evidence-dir", proof))
    assert prove["status"] == "PROVEN", prove
    verify_proof = ("verify-pdr", manifest, "--property", "ordered", "--evidence-dir", proof)
    assert "Q3A_PDR_CERTIFICATE VERIFIED" in run(*verify_proof)
    main_list.write_text(list_text.replace("+ENABLE\n", "+ENABLE=0\n"), encoding="utf-8")
    run("--lower-project", manifest)
    run(*verify_proof, error="identity does not match")
    main_list.write_text(list_text, encoding="utf-8")

    bundle = root / "bundle"
    cover = json.loads(run("prove", manifest, "--engine", "pdr", "--property", "observed",
                           "--evidence-dir", root / "cover-proof", "--bundle-dir", bundle))
    assert cover["status"] == "COVERED", cover
    for original in (main_list, nested_list, root_list):
        rel = original.relative_to(project).as_posix()
        snapshot = bundle / "source-snapshot/filelists" / rel
        assert snapshot.read_bytes() == original.read_bytes(), rel
        original.unlink()
    manifest.unlink()
    (project / "rtl").rename(root / "offline-rtl")
    shared.rename(root / "offline-shared")
    verify_bundle = ("--verify-bundle", bundle, "--require-source-model")
    reopened = run(*verify_bundle)
    assert "Q3A_BUNDLE_SOURCE_MODEL VERIFIED" in reopened and "Q3A_BUNDLE_STATUS REVALIDATED" in reopened
    (bundle / "source-snapshot/filelists/lists/root.f").write_bytes(b"tampered\n")
    run(*verify_bundle, error="mismatch")

    (root / "offline-rtl").rename(project / "rtl")
    (root / "offline-shared").rename(shared)
    invalid = write(project / "invalid.q3a", HEADER + 'filelist "lists/invalid.f"\n')
    write(root / "outside.f", "# not an authorized list\n")
    library_checks(run, write, root, project, shared)
    root_boundary_checks(run, write, root / "root-boundary")

    for contents, diagnostic in (
        ("-F invalid.f\n", "cyclic filelist reference"),
        ("-F ../../outside.f\n", "outside the project root and declared source_root"),
        ("-y\n", "-y requires a library directory"),
        ("+libext+../sv\n", "invalid +libext filename suffix"),
        ("x " * 65537, "combined filelist token limit exceeded"),
        ("+define+" + "+".join(["FLAG"] * 65537), "combined filelist directive limit exceeded"),
        ('+define+"INVALID NAME"=1\n', "invalid filelist macro identifier"),
        ("+define+WIDTH=2+WIDTH=3\n", "conflicting redefinition"),
        ('"../rtl/top file.sv"\n"../rtl/top file.sv"\n', "duplicate source path"),
        ('"$(RTL)/top.sv"\n', "filelist paths must be relative and explicit"),
    ):
        write(project / "lists/invalid.f", contents)
        run("--lower-project", invalid, error=f"invalid.f:")
        run("--lower-project", invalid, error=diagnostic)


def library_checks(run, write, root, project, shared):
    write(project / "rtl/lib_test.sv", """module top(input logic clk, d, output logic q);
  if (1) begin : generated
    selected u_select (.d(d), .q(q));
  end
  p_equal: assert property (@(posedge clk) q == d);
  c_observe: cover property (@(posedge clk) q);
endmodule
""")
    wrong = "module selected(input logic d, output logic q); assign q = ~d; endmodule\n"
    write(project / "rtl/lib one/selected.sv", wrong)
    write(project / "rtl/lib two/selected.preferred", wrong)
    write(project / "rtl/lib one/selected.preferred",
          "module selected(input logic d, output logic q); inner u_inner(.d(d), .q(q)); endmodule\n")
    write(project / "rtl/lib one/unused.preferred", "class compiled_only_if_referenced; endclass\n")
    write(shared / "lib/inner.sv", "module inner(input logic d, output logic q); assign q = d; endmodule\n")
    options = '-y "lib one" -y "lib two" -y ../../shared/lib\n+libext+.preferred+.sv\n'
    library_list = write(project / "rtl/with-library.f", "lib_test.sv\n" + options)
    manifest = write(project / "with-library.q3a", HEADER + 'filelist "rtl/with-library.f"\n')
    bundle = root / "library-bundle"
    proof = root / "library-proof"
    result = json.loads(run("prove", manifest, "--engine", "pdr", "--property", "p_equal",
                            "--evidence-dir", proof))
    assert result["status"] == "PROVEN", result
    assert "Q3A_PDR_CERTIFICATE VERIFIED" in run(
        "verify-pdr", manifest, "--property", "p_equal", "--evidence-dir", proof)
    witness = json.loads(run("prove", manifest, "--engine", "pdr", "--property", "c_observe",
                             "--evidence-dir", root / "library-cover-proof", "--bundle-dir", bundle))
    assert witness["status"] == "COVERED", witness
    rtl = bundle / "source-snapshot/rtl"
    assert (rtl / "rtl/lib one/selected.preferred").is_file()
    assert (rtl / "q3a_external/0/lib/inner.sv").is_file()
    assert not (rtl / "rtl/lib one/selected.sv").exists()
    assert not (rtl / "rtl/lib one/unused.preferred").exists()
    assert not (rtl / "rtl/lib two").exists()
    for path in (project / "rtl/lib one", project / "rtl/lib two", shared / "lib"):
        path.rename(path.with_name(path.name + "-offline"))
    assert "Q3A_BUNDLE_SOURCE_MODEL VERIFIED" in run("--verify-bundle", bundle, "--require-source-model")
    for path in (project / "rtl/lib one", project / "rtl/lib two", shared / "lib"):
        path.with_name(path.name + "-offline").rename(path)
    write(project / "rtl/explicit.sv", "module selected(input logic d, output logic q); assign q=d; endmodule\n")
    write(library_list, "lib_test.sv\nexplicit.sv\n" +
          options.replace('-y "lib one" -y "lib two"', '-y "lib two" -y "lib one"'))
    explicit = json.loads(run("prove", manifest, "--engine", "pdr", "--property", "p_equal",
                              "--evidence-dir", root / "explicit-library-proof"))
    assert explicit["status"] == "PROVEN", explicit
    write(project / "rtl/lib one/top.sv", (project / "rtl/lib_test.sv").read_text(encoding="utf-8"))
    write(library_list, options)
    run("--lower-project", manifest)
    write(library_list, "lib_test.sv\n" + options.replace("+libext+.preferred+.sv", "+libext+.missing"))
    run("--elaborate-project", manifest, error="unresolved module 'selected'")
    write(project / "rtl/lib one/selected.preferred", "module wrong_name; endmodule\n")
    write(library_list, "lib_test.sv\n" + options)
    run("--lower-project", manifest, error="does not define requested module 'selected'")


def root_boundary_checks(run, write, root):
    project = root / "project"
    shared = root / "shared"
    other = root / "other"
    top_source = '''`include "HEADER"
module top(input logic clk, output logic q);
  assign q = `VALUE;
  observed: cover property (@(posedge clk) q);
endmodule
'''
    write(shared / "cfg.svh", "`define VALUE 1'b1\n")
    write(other / "cfg.svh", "`define VALUE 1'b1\n")
    write(project / "q3a_external/0/cfg.svh", "`define VALUE 1'b0\n")
    write(project / "top.sv", top_source.replace("HEADER", "q3a_external/0/cfg.svh"))
    conflict = write(project / "conflict.q3a", HEADER + 'source systemverilog "top.sv"\n')
    run("--lower-project", conflict, error="external source_root namespace conflicts with project path")
    (project / "q3a_external").rename(project / "local-only")

    ext_top = write(shared / "sub/top.sv", top_source.replace("HEADER", "../../1/cfg.svh"))
    ext_sources = HEADER + 'source_root "../other"\nsource systemverilog "../shared/sub/top.sv"\n'
    external = write(project / "external.q3a", ext_sources)
    run("--lower-project", external, error="include path crosses its source root")
    write(ext_top, top_source.replace("HEADER", "../../0/cfg.svh"))
    run("--lower-project", external, error="include path crosses its source root")

    def cover(project_manifest, name):
        bundle = root / (name + "-bundle")
        result = json.loads(run("prove", project_manifest, "--engine", "pdr", "--property", "observed",
                                "--evidence-dir", root / (name + "-proof"), "--bundle-dir", bundle))
        assert result["status"] == "COVERED", result
        replay = run("--verify-bundle", bundle, "--require-source-model")
        assert "Q3A_BUNDLE_SOURCE_MODEL VERIFIED" in replay and "Q3A_BUNDLE_STATUS REVALIDATED" in replay

    write(ext_top, top_source.replace("HEADER", "../cfg.svh"))
    cover(external, "same-root")
    write(ext_top, top_source.replace("HEADER", "cfg.svh"))
    external = write(external, ext_sources + 'include_dir "q3a_external/1"\n')
    cover(external, "explicit-search")

    # A local source_root allocates no external namespace.
    write(project / "q3a_external/0/top.sv", top_source.replace("HEADER", "../cfg.svh"))
    write(project / "q3a_external/cfg.svh", "`define VALUE 1'b1\n")
    local = write(project / "local.q3a", 'Q3AFORMAL_PROJECT 2\ntop top\nsource_root "."\n'
                  'source systemverilog "q3a_external/0/top.sv"\n')
    cover(local, "local")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sourcecheck", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="q3a-filelist-") as directory:
        check(args.sourcecheck.resolve(), Path(directory))
    print("PASS: ordered filelists, relative paths, library lookup, proof identity, and offline bundle replay")
