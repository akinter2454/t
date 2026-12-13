#!/usr/bin/env python3
"""Regression guard for the global casual energy balance."""
from pathlib import Path
import re
from tamapoke_version import require_semver

root = Path(__file__).resolve().parents[1]
ino = (root / 'TamaPoke.ino').read_text(encoding='utf-8')
h = (root / 'pet.h').read_text(encoding='utf-8')
cpp = (root / 'pet.cpp').read_text(encoding='utf-8')

FW_VERSION = require_semver(root)
expected = {
    'ENERGY_SLEEP_RECOVERY': 10,
    'ENERGY_AWAKE_DECAY_MINUTES': 15,
    'ENERGY_OVERWEIGHT_DECAY_MINUTES': 30,
    'ENERGY_DEF_BASE_COST': 1,
    'ENERGY_DEF_SCORE_DIVISOR': 24,
    'ENERGY_DEF_MAX_COST': 4,
    'ENERGY_ATK_COST': 2,
    'ENERGY_SPE_COST': 1,
    'ENERGY_HP_COST': 1,
    'ENERGY_PLAY_COST': 1,
}
for name, value in expected.items():
    assert re.search(rf'^#define {name} {value}$', h, re.M), (name, value)

# Live sleep, power-off catch-up and inactive care-slot catch-up must all use
# the same fast recovery. Awake drain is deliberately much slower, while the
# overweight surcharge has its own still-slower cadence.
offline = cpp.split('uint32_t Pet::applyOfflineMinutes(uint32_t mins) {',1)[1].split('void Pet::syncClock(',1)[0]
live = cpp.split('void Pet::tick(',1)[1].split('void Pet::',1)[0]
for path in (offline, live):
    assert 'energy = clamp100(energy + ENERGY_SLEEP_RECOVERY);' in path
    assert 'ageMinutes % ENERGY_AWAKE_DECAY_MINUTES == 0' in path
    assert 'ageMinutes % ENERGY_OVERWEIGHT_DECAY_MINUTES == 0' in path
assert cpp.count('applyOfflineMinutes(mins)') == 2
assert 'energy = clamp100(energy + 6);' not in cpp

assert 'min<uint16_t>(ENERGY_DEF_MAX_COST, ENERGY_DEF_BASE_COST + score / ENERGY_DEF_SCORE_DIVISOR)' in cpp
assert 'dropTo(energy, ENERGY_ATK_COST, 8)' in cpp
assert 'dropTo(energy, ENERGY_SPE_COST, 8)' in cpp
assert 'dropTo(energy, ENERGY_HP_COST, 8)' in cpp
assert 'clamp100(energy - ENERGY_PLAY_COST)' in cpp
extras = (root / 'game_extras.cpp').read_text(encoding='utf-8')
assert 'pet.energy + 70' in extras
event = extras.split('bool GameExtras::resolveEvent(',1)[1].split('void GameExtras::claimEvent()',1)[0]
assert 'choice!=0' in event and 'giveItem(_eventRewardId,_eventRewardCount)' in event
assert 'pet.energy' not in event  # single-choice events grant rewards, not energy penalties

print('casual energy OK: 15-min awake drain, 30-min overweight surcharge, lower activity costs, reward-only events, 10/min sleep recovery')
