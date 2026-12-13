#!/usr/bin/env python3
from pathlib import Path
from tamapoke_version import require_semver
r=Path(__file__).resolve().parents[1]
ino=(r/'TamaPoke.ino').read_text(encoding='utf-8'); html=(r/'tools/Digimon-SD-Pack-Maker.html').read_text(encoding='utf-8')
fmt=(r/'digi_sprite_format.h').read_text(encoding='utf-8')
checks={'version': bool(require_semver(r)),'48x48':'DIGI_FRAME_MAX = 48' in ino and '15*48*48*2' in html,
'legacy':'dgi1=!memcmp(h,"DGI1",4)' in fmt and 'dgi2=!memcmp(h,"DGI2",4)' in fmt,
'DGI3':'dgi3=!memcmp(h,"DGI3",4)' in fmt and 'dgi4=!memcmp(h,"DGI4",4)' in fmt and 'dgiHeader(id,frames)' in html,
'black-safe':'x.transparent=(dgi3||dgi4)?1:0' in fmt and 'if(a<32)return 1' in html,
'roundtrip':'validateDgi(cat(head,pix),id,15)' in html,'nested':'async function batchPack(inners)' in html}
bad=[k for k,v in checks.items() if not v]
if bad: raise SystemExit('DGI format FAIL: '+', '.join(bad))
print('DGI3/DGI4 OK: 48x48, 3/15 frames, black-safe transparency, validation, DGI1/DGI2 compatibility')
