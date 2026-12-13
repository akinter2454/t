#!/usr/bin/env python3
from pathlib import Path
import subprocess, tempfile
r = Path(__file__).resolve().parents[1]
ino = (r/'TamaPoke.ino').read_text()
pet = (r/'pet.cpp').read_text()
slots = (r/'care_slots.cpp').read_text()
assert 'GrowthClock::advance(levelMinutes, sleepLevelRemainder, 1, sleeping)' in pet
assert pet.count('applyOfflineMinutes(mins)') == 2
assert 'prefs.putUChar("lvslp", GrowthClock::encode(sleepLevelRemainder))' in pet
assert 'GrowthClock::decode(prefs.getUChar("lvslp", 0))' in pet
assert 'o.sleepLevelRemainder = GrowthClock::encode(sleepLevelRemainder)' in pet
assert 'GrowthClock::decode(o.sleepLevelRemainder)' in pet
assert 'GrowthClock::encode(GrowthClock::decode(s.sleepLevelRemainder))' in slots
assert 'return careSummaryLevel(cs, nowEpoch);' in ino
assert 'GrowthClock::minutesRemaining(pet.levelClockMinutes(), pet.sleepLevelRemainder, pet.sleeping)' in ino
assert 'MAX Lv.100' in ino
assert (r/'TamaPoke.ino').read_bytes() == (r/'firmware_source/TamaPoke.ino').read_bytes()
start = ino.index('static uint8_t careSummaryLevel(const CareSnapshot &cs, uint32_t nowEpoch) {')
summary = ino[start:ino.index('\n}', start)+2]
cpp = r'''
#include "growth_clock.h"
#include <cassert>
#include <cstdio>
struct CareSnapshot {uint32_t levelMinutes=0,ageMinutes=0,parkedEpoch=1000;uint8_t sleepLevelRemainder=0;bool frozen=false,starterPick=false,sleeping=false;int16_t speciesId=1;};
struct Pet { static uint32_t migrateLegacyLevelMinutes(uint32_t age){return age/5;} };
''' + summary + r'''
int main(){
 using namespace GrowthClock;
 assert(GROWTH_AWAKE_MINUTES_PER_LEVEL==10 && SLEEP_MINUTES_PER_LEVEL==30);
 unsigned migrationCases=0;
 // Every historical within-level position, including all 100 visible levels.
 for(uint32_t u=0;u<=198;u++) for(uint8_t old=0;old<5;old++) {
  uint8_t f=decode(old); assert(f==old*12); assert(decode(encode(f))==f);
  assert((uint32_t)f*5 == (uint32_t)old*quantum); ++migrationCases;
 }
 for(uint8_t f=0;f<quantum;f++) assert(decode(encode(f))==f);
 uint32_t u=0;uint8_t f=0;
 advance(u,f,9,false);assert(u==1&&f==48&&minutesRemaining(u,f,false)==1);
 advance(u,f,1,false);assert(u==2&&f==0);
 u=0;f=0;advance(u,f,29,true);assert(u==1&&f==56&&minutesRemaining(u,f,true)==1);
 advance(u,f,1,true);assert(u==2&&f==0);
 u=0;f=0;advance(u,f,5,false);advance(u,f,15,true);assert(u==2&&f==0);
 u=0;f=0;advance(u,f,990,false);assert(u==cap&&f==0&&minutesRemaining(u,f,false)==0&&intoLevel(u,f)==perLevel);
 advance(u,f,0xffffffffu,false);assert(u==cap&&f==0);
 // Bulk offline and one-minute live growth agree from arbitrary saved states.
 unsigned comparisons=0;
 for(uint32_t start=0;start<198;start+=7) for(uint8_t rem=0;rem<quantum;rem+=7) for(bool asleep : {false,true}) {
  uint32_t a=start,b=start;uint8_t x=rem,y=rem;
  for(int i=0;i<137;i++){advance(a,x,1,asleep);x=decode(encode(x));}
  advance(b,y,137,asleep);assert(a==b&&x==y);
  CareSnapshot cs;cs.levelMinutes=start;cs.sleepLevelRemainder=encode(rem);cs.sleeping=asleep;
  assert(careSummaryLevel(cs,cs.parkedEpoch+137*60)==1+b/2);++comparisons;
 }
 CareSnapshot cs;cs.frozen=true;assert(careSummaryLevel(cs,cs.parkedEpoch+300*60)==1);
 cs.frozen=false;cs.starterPick=true;assert(careSummaryLevel(cs,cs.parkedEpoch+300*60)==1);
 cs.starterPick=false;cs.speciesId=-1;assert(careSummaryLevel(cs,cs.parkedEpoch+12*60)==1);assert(careSummaryLevel(cs,cs.parkedEpoch+13*60)==2);
 printf("Growth PASS: %u legacy fraction cases, %u live/offline/snapshot comparisons, mixed sleep, freeze, egg, max level, overflow and remaining-time checks.\n",migrationCases,comparisons);
}
'''
cpp='#include <initializer_list>\n'+cpp
with tempfile.TemporaryDirectory() as t:
 p=Path(t);(p/'growth.cpp').write_text(cpp)
 subprocess.run(['g++','-std=c++11','-Wall','-Wextra','-I'+str(r),str(p/'growth.cpp'),'-o',str(p/'growth')],check=True)
 subprocess.run([str(p/'growth')],check=True)
