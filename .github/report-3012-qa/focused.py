from pathlib import Path
import runpy
import sys

test, executable, checker, output = map(Path, sys.argv[1:])
output.mkdir()
sys.argv = [str(test), str(executable), str(checker)]
scope = {'__name__': 'report_3012_regression', '__file__': str(test)}
rewrite = runpy.run_path(str(test.with_name('qualify_r18_release.py')))['release_commands']
source = test.read_text(encoding='utf-8').split('\nwith tempfile.TemporaryDirectory(', 1)[0]
exec(compile(rewrite(source), str(test), 'exec'), scope)
for name in (
    'unpacked_element_width_queries',
    'packed_type_width_queries',
    'packed_expression_width_queries',
    'event_compound_clock_and_reset',
    'report_2412_symbolic_memory',
):
    scope[name](output)
    print(f'{name}: PASS', flush=True)