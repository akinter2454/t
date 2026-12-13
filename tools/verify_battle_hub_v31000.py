#!/usr/bin/env python3
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
ino=(ROOT/'TamaPoke.ino').read_text(encoding='utf-8')

def need(ok,msg):
    if not ok: raise SystemExit('FAIL: '+msg)

need('bool battleHubOpen = false;' in ino, 'battle hub state missing')
need('void renderBattleHub()' in ino and 'void battleHubTap(int16_t x, int16_t y)' in ino, 'battle hub renderer/touch missing')
need('case 2: snprintf(out, n, "모험")' in ino, 'main menu does not show adventure')
need('else if (i == 2) { openBattleHub(); }' in ino, 'main menu does not route to adventure')
main = ino.split('AdventureEntry ADVENTURE_MAIN[] = {', 1)[1].split('};', 1)[0]
extra = ino.split('AdventureEntry ADVENTURE_EXTRA[] = {', 1)[1].split('};', 1)[0]
for label in ['야생 대면', '체육관', '탐험·보물', '추가 도전']:
    need(label in main, f'adventure front page missing {label}')
for label in ['타입 보스', '배틀 타워', '라이벌 트레이너']:
    need(label in extra and label not in main, f'advanced battle not grouped: {label}')
need('if (dir < 0) { openBattleHub(); }' in ino, 'home left swipe does not open adventure')
need('uiDrawCenteredFit("모험으로", CX, 388' in ino, 'gym list does not return to adventure')
region=ino[ino.index('static void renderRegionPick(uint8_t mode) {'):ino.index('// The region pill under a waiting egg') ]
need('gfx->print(T(S_LAN))' not in region, 'gym region chooser still duplicates LAN')
for screen in ['boss', 'tower', 'rival']:
    need(f'{screen}Open = false; openBattleHub(true)' in ino, f'{screen} does not return to challenges')
adv=ino[ino.index('void renderExplore() {'):ino.index('void renderBoss() {')]
need('탐험 보상 받기' in adv and '보물 받기' in adv and 'TREASURE_CHESTS' in adv,
     'exploration and treasure controls are not on the same screen')
need('if (pickOpen) { returnFromPicker(); return; }' in ino,
     'vertical swipe does not use the normal battle-picker return path')
print('PASS: adventure front page, grouped challenges, and shared expedition and treasure screen')
