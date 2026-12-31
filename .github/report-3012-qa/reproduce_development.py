import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import subprocess

parser=argparse.ArgumentParser()
parser.add_argument('exe',type=Path)
parser.add_argument('source',type=Path)
parser.add_argument('output',type=Path)
parser.add_argument('--expected-source', required=True)
opts=parser.parse_args()
exe=opts.exe.resolve()
opts.output.mkdir()
identity=json.loads(subprocess.check_output([exe,'--version'],encoding='utf-8'))
assert identity["source_commit"] == opts.expected_source and identity["source_dirty"] is False, identity
print(json.dumps(identity),flush=True)
(opts.output/'version.json').write_text(json.dumps(identity,indent=2),encoding='utf-8')
top=(opts.source/'top.sv').read_text(encoding='utf-8')
variants=sorted(opts.source.glob('dut_*.sv'))
assert len(variants)==7

def check(pair):
    src, mode=pair
    name=src.stem[4:]
    dest=opts.output/name/mode
    (dest/'src').mkdir(parents=True)
    rtl=src.read_text(encoding='utf-8')
    checker=top
    if mode=='async':
        profile='Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT'
        proof=['dev-prove-events','project.q3a','--property','u_chk.p_xor','--output-dir','evidence']
        verify=['dev-verify-event-proof','project.q3a','--property','u_chk.p_xor','--evidence-dir','evidence']
    else:
        profile='Q3A-P0-R0.10'
        rtl=rtl.replace('always_ff @(posedge clk or negedge rst_n)','always_ff @(posedge clk)')
        checker=checker.replace(' disable iff (!rst_n)','')
        proof=['prove','project.q3a','--engine','pdr','--property','u_chk.p_xor','--evidence-dir','evidence']
        verify=['verify-pdr','project.q3a','--property','u_chk.p_xor','--evidence-dir','evidence']
    (dest/'src/dut.sv').write_text(rtl,encoding='utf-8',newline='\n')
    (dest/'src/top.sv').write_text(checker,encoding='utf-8',newline='\n')
    (dest/'project.q3a').write_text('Q3AFORMAL_PROJECT 2\ntop top\nsource systemverilog "src/dut.sv"\n'
                                f'source systemverilog "src/top.sv"\noption profile {profile}\n',
                                encoding='utf-8',newline='\n')
    def run(label,args):
        result=subprocess.run([exe,*args],cwd=dest,capture_output=True,encoding='utf-8',timeout=180)
        (dest/f'{label}.txt').write_text(result.stdout,encoding='utf-8')
        (dest/f'{label}.stderr.txt').write_text(result.stderr,encoding='utf-8')
        return result
    elab=run('elaborate',['--elaborate-project','project.q3a','--json'])
    attempt=run('prove',proof+['--max-depth','8','--timeout-ms','60000'])
    ea=json.loads(elab.stdout)['status']
    pa=json.loads(attempt.stdout)['status']
    expected=('ELABORATED','PROVEN')
    if (ea,pa)!=expected:
        raise AssertionError((name,mode,expected,ea,pa,elab.stderr,attempt.stderr))
    result=run('verify',verify)
    assert result.returncode==0 and ('PROOF_REVALIDATED' if mode=='async' else 'Q3A_PDR_CERTIFICATE VERIFIED') in result.stdout, (
        name,mode,result.stdout,result.stderr)
    checked=', certificate verified'
    return f'{name} / {mode}: {ea}, {pa}{checked}'

with ThreadPoolExecutor(max_workers=2) as pool:
    for row in pool.map(check, [(src,mode) for src in variants for mode in ('async','sync')]):
        print(row,flush=True)