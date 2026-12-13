#!/usr/bin/env python3
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
ino=(ROOT/'TamaPoke.ino').read_text(encoding='utf-8')
h=(ROOT/'game_extras.h').read_text(encoding='utf-8')
cpp=(ROOT/'game_extras.cpp').read_text(encoding='utf-8')

def need(ok,msg):
    if not ok: raise SystemExit('FAIL: '+msg)
need('eventChoiceKo(uint8_t choice)' in h, 'event choice API missing')
need('resolveEvent(uint8_t choice, Pet &pet' in h, 'event resolution API missing')
need('const char *GameExtras::eventChoiceKo' in cpp and 'bool GameExtras::resolveEvent' in cpp, 'event choice implementation missing')
need('choice!=0' in cpp and '_eventId=0' in cpp,'single claim missing')
need('extras.resolveEvent(choice, pet, eventResultText' in ino, 'touch does not resolve chosen event')
need('extras.eventChoiceKo(0)' in ino and 'extras.eventChoiceKo(1)' not in ino, 'single event claim not rendered')
need('eventResultUntil = millis() + 3200' in ino, 'event outcome feedback banner missing')
need('_eventCount>=2' in cpp and 'pet.ageMinutes-_lastEventMinute<180' in cpp, 'existing event cadence changed unexpectedly')
print('PASS: single-claim random nurture events with persistent cadence and feedback')
