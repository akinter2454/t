#!/usr/bin/env python3
"""Host check of Arduino-style injected prototypes for sketch-local types.
This is not arduino-cli preprocessing or a full ESP32 compile.
"""
import re
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[1]
s = (root/'TamaPoke.ino').read_text(encoding='utf-8')
assert s == (root/'firmware_source/TamaPoke.ino').read_text(encoding='utf-8')
header = '#include "sketch_types.h"'
assert s.count(header) == 1
assert s.index(header) < s.index('Arduino_DataBus *bus')
# Match the top-level named types defined in the sketch itself.
types = re.findall(r'^(?:struct|class|enum(?: class)?)\s+(\w+)\s*(?:\:[^\n{]+)?\s*\{', s, re.M)
# Locate one-line and multiline top-level function definitions whose signatures
# refer to these types. Ignore uses confined to function bodies.
functions = []
for m in re.finditer(r'^([\w][\w :*&,<>]*?\b\w+\s*\([^;{}]*?\))\s*\{', s, re.M):
    sig = m.group(1)
    if any(re.search(r'\b'+re.escape(t)+r'\b', sig) for t in types):
        functions.append((sig, m.start()))
expected = {'nextChallenge', 'adventureEntryButton', 'exploreRegionButton', 'digiCacheFor'}
names = {re.search(r'(\w+)\s*\(',sig).group(1) for sig,_ in functions}
assert expected <= names, (expected,names)
protos = []
for sig, start in functions:
    assert re.search(re.escape(sig)+r'\s*;', s[:start]), 'missing explicit prototype: '+sig
    protos.append(sig+';')
# The exact extracted signatures are compiled before any struct body, just as
# when Arduino inserts prototypes near the includes. Negative control proves
# the fixture reproduces the reported missing-type failure without the header.
with tempfile.TemporaryDirectory() as d:
    p = Path(d)/'injected.cpp'
    def compile_text(text):
        p.write_text(text,encoding='utf-8')
        return subprocess.run(['g++','-std=c++11','-fsyntax-only','-I',str(root),str(p)],capture_output=True,text=True)
    block='\n'.join(protos)+'\n'
    bad=compile_text('#include <stdint.h>\n'+block)
    assert bad.returncode != 0 and 'does not name a type' in bad.stderr, bad.stderr
    good=compile_text(header+'\n'+block)
    assert good.returncode == 0, good.stderr
print('PASS: Arduino-style early prototype regression, '+str(len(protos))+' local-type function signatures: '+', '.join(sorted(names)))
