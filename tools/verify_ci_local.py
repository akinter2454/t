#!/usr/bin/env python3
"""Run all unique Python regression checks from CI, without network/build steps.
Missing generated PMD catalog checks are explicitly deferred, never marked PASS.
"""
import re, sys, subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
root=Path(__file__).resolve().parents[1]
wf=(root/'.github/workflows/main.yml').read_text()
checks=[]
for line in wf.splitlines():
    m=re.search(r'python3\s+(?:"\$GITHUB_WORKSPACE/)?(tools/(?:verify_|test_|generate_digimon_types)[\w.]+\.py)"?(\s+--check)?',line)
    if m:
        cmd=[m[1]]+(['--check'] if m[2] else [])
        if cmd not in checks: checks.append(cmd)
def run(cmd):
    if cmd[0] in ('tools/verify_regional_evolutions.py','tools/verify_canonical_forms.py') and not (root/'tools/pmd_catalog.json').is_file():
        return 'DEFER', cmd, 'requires sync_pmd_catalog.py'
    try:
        r=subprocess.run([sys.executable,*cmd],cwd=root,capture_output=True,text=True,timeout=180)
        return ('FAIL' if r.returncode else 'PASS'),cmd,r.stdout+r.stderr
    except subprocess.TimeoutExpired:
        return 'FAIL',cmd,'timeout'
passed=failed=deferred=0
with ThreadPoolExecutor(max_workers=6) as pool:
    for status,cmd,out in pool.map(run,checks):
        print(status+':',*cmd,flush=True)
        if status=='PASS': passed+=1
        elif status=='FAIL': failed+=1;print(out,flush=True)
        else: deferred+=1;print(out,flush=True)
print(f'PASS={passed} FAIL={failed} DEFER={deferred} TOTAL={len(checks)}')
raise SystemExit(1 if failed else 0)
