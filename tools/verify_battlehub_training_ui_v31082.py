#!/usr/bin/env python3
from pathlib import Path
import re, sys
ROOT=Path(__file__).resolve().parents[1]
ino=(ROOT/'TamaPoke.ino').read_text(encoding='utf-8')
mir=(ROOT/'firmware_source/TamaPoke.ino').read_text(encoding='utf-8')
inst=(ROOT/'TamaPoke-KO-OneClick-Installer.html').read_text(encoding='utf-8')
wf=(ROOT/'.github/workflows/main.yml').read_text(encoding='utf-8')
checks=[]
def ck(n,v): checks.append((n,bool(v)))

m=re.search(r'^#define\s+FW_VERSION\s+"(\d+)\.(\d+)\.(\d+)"',ino,re.M)
ck('FW v3.108.2+', bool(m) and tuple(map(int,m.groups())) >= (3,108,2))
ck('root/mirror exact', ino == mir)

hub=re.search(r'void renderBattleHub\(\) \{(.*?)\n\}',ino,re.S)
tap=re.search(r'void battleHubTap\(int16_t x, int16_t y\) \{(.*?)\n\}',ino,re.S)
h=hub.group(1) if hub else ''
t=tap.group(1) if tap else ''
ck('adventure uses one compact list', 'const AdventureEntry *entries = ADVENTURE_MAIN' in h)
ck('adventure cards have at least 44px touch height', '94 + 67 * row, 342, 56' in ino)
ck('adventure cards use the same layout for drawing and taps',
   'adventureEntryButton(i)' in h and 'adventureEntryButton(i).contains(x, y)' in t)
ck('adventure back button matches its touch bounds', 'ADVENTURE_BACK.draw' in h and 'ADVENTURE_BACK.contains' in t)
ck('explore opens directly from the front page',
   'case ADVENTURE_EXPLORE:' in t and 'exploreOpen = true;' in t)
ck('LAN remains absent from hub', 'LAN 배틀' not in h and 'lanOpen = true' not in t)

fx=re.search(r'static void drawTrainingFx\(\) \{(.*?)\n\}',ino,re.S)
f=fx.group(1) if fx else ''
ck('training feedback no longer uses success ring/check sprites', 'FX_SUCCESS_A' not in f and 'FX_SUCCESS_B' not in f)
ck('training overlay feedback is disabled or compact', (not f.strip()) or ('FX_IMPACT_A' in f and 'FX_IMPACT_B' in f) or ('Intentionally empty' in f))
ck('training success scoring unchanged', 'startTrainingFx' in ino and 'defFeedback < 4' in ino and 'hpFeedback < 4' in ino)

mi=re.search(r'const\s+FW_VERSION\s*=\s*"([^"]+)"',inst)
ck('installer v3.108.2+ marker', bool(mi) and tuple(map(int, mi.group(1).split('-',1)[0].split('.'))) >= (3,108,2))
ck('workflow runs v3.108.2 verifier twice', wf.count('verify_battlehub_training_ui_v31082.py') >= 2)

bad=[n for n,v in checks if not v]
for n,v in checks: print(('PASS' if v else 'FAIL')+': '+n)
print(f'\n{len(checks)-len(bad)}/{len(checks)} checks passed')
if bad: sys.exit(1)
