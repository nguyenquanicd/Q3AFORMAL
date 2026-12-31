import argparse
import json
from pathlib import Path
import shutil
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument('executable', type=Path)
parser.add_argument('candidate')
parser.add_argument('fixtures', type=Path)
parser.add_argument('output', type=Path)
parser.add_argument('--release', action='store_true')
args = parser.parse_args()
exe = args.executable.resolve()
identity = json.loads(subprocess.check_output([exe, '--version'], encoding='utf-8'))
assert identity['source_commit'] == args.candidate and identity['source_dirty'] is False, identity
print(json.dumps(identity), flush=True)
args.output.mkdir()
cases = sorted(args.fixtures.iterdir())
assert len(cases) == 10, cases
for case in cases:
    output = args.output / case.name
    output.mkdir()
    shutil.copyfile(case / 'dut.sv', output / 'dut.sv')
    manifest = (case / 'project.q3a').read_text(encoding='utf-8')
    if args.release:
        manifest = manifest.replace('Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT', 'Q3A-EVENT-MASK-R18')
    (output / 'project.q3a').write_text(manifest, encoding='utf-8')
    command = 'check-events' if args.release else 'dev-check-events'
    result = subprocess.run([exe, command, 'project.q3a', '--property', 'a_delay',
                             '--output-dir', 'evidence', '--frames', '8', '--timeout-ms', '60000'],
                            cwd=output, capture_output=True, encoding='utf-8', timeout=150)
    (output / 'stdout.json').write_text(result.stdout, encoding='utf-8')
    (output / 'stderr.txt').write_text(result.stderr, encoding='utf-8')
    verdict = json.loads(result.stdout)
    assert result.returncode == 1 and verdict['status'] == 'BOUNDED_COMPLETE' and verdict['bounded_status'] == 'BOUNDED_PASS', verdict
    print(f"{case.name}: {verdict['status']} {verdict['bounded_status']}", flush=True)