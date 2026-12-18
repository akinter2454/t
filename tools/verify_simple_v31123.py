#!/usr/bin/env python3
"""Run real GameExtras code on a host with in-memory NVS and minimal Arduino/Pet stubs."""
from pathlib import Path
import subprocess,tempfile
root=Path(__file__).resolve().parents[1]
workflow=(root/'.github/workflows/main.yml').read_text(encoding='utf-8')
assert workflow==(root/'GITHUB_WORKFLOW_COPY.txt').read_text(encoding='utf-8'), 'workflow mirror differs'
for obsolete in ('random(100) < 16 ? 8','random(100) < 8 ? XITEM_GOLD_CROWN'):
 assert obsolete not in workflow, 'obsolete exploration reward grep returned: '+obsolete
arduino='''#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
using std::min; using std::max;
long random(long); long random(long,long); uint32_t millis();
#define PROGMEM
'''
prefs='''#pragma once
#include <stdint.h>
#include <stddef.h>
#include <map>
#include <string>
#include <vector>
#include <cstring>
class Preferences {public:
 static std::map<std::string,std::vector<uint8_t>> data;
 bool begin(const char*,bool=false){return true;}
 size_t getBytesLength(const char*k){auto i=data.find(k);return i==data.end()?0:i->second.size();}
 size_t getBytes(const char*k,void*out,size_t cap){auto n=getBytesLength(k);if(n>cap||!n)return 0;memcpy(out,data[k].data(),n);return n;}
 size_t putBytes(const char*k,const void*p,size_t n){auto b=(const uint8_t*)p;data[k]=std::vector<uint8_t>(b,b+n);return n;}
 #define KV(T,N) T get##N(const char*k,T def=0){T v;return getBytes(k,&v,sizeof(v))==sizeof(v)?v:def;} size_t put##N(const char*k,T v){return putBytes(k,&v,sizeof(v));}
 KV(bool,Bool) KV(uint8_t,UChar) KV(uint16_t,UShort) KV(int16_t,Short) KV(uint32_t,UInt)
 #undef KV
};
'''
cpp=r'''#include "game_extras.cpp"
#include <cassert>
std::map<std::string,std::vector<uint8_t>> Preferences::data;
const uint16_t DIGI_SPECIES_COUNT=606;
uint8_t creatureType1(int16_t){return T_NORMAL;}
static long roll=99;
long random(long n){return n?roll%n:0;} long random(long a,long b){return a+random(b-a);}
uint32_t millis(){return 0;}
void Pet::checkLearnGates(){} void Pet::saveNow(){} bool Pet::makeCurrentShiny(){return false;} bool Pet::knowsMove(uint8_t)const{return false;}
int main(){
 Preferences p; RewardProgress old{};old.items[XITEM_TRAIN]=8;old.items[XITEM_IV]=4;old.tms[T_FIRE]=3;old.tms[T_WATER]=2;old.mapPieces=4;old.treasureState=1;old.dailyCareDay=100;old.exploreReady=1;old.exploreRewardKind=REWARD_ITEM;old.exploreRewardId=XITEM_CARE;old.exploreRewardCount=2;
 p.putBytes("xrewards",&old,sizeof(old));
 GameExtras e;e.begin();assert(e.itemCount(XITEM_EXP)==7&&e.itemCount(XITEM_TRAIN)==8&&e.itemCount(XITEM_IV)==4&&e.totalTmCount()==5&&e.mapPieces()==0);assert(e.tmCount(T_NORMAL)==5);assert(e.consumeTm(T_NORMAL)&&e.totalTmCount()==4);
 Pet pet;pet.speciesId=1;pet.levelMinutes=20;pet.sleepLevelRemainder=42;pet.ageMinutes=100;pet.lastSeenEpoch=100*86400UL;
 assert(e.useItem(XITEM_EXP,pet));assert(pet.level()==12&&pet.sleepLevelRemainder==42&&e.itemCount(XITEM_EXP)==6);
 pet.frozen=true;assert(!e.useItem(XITEM_EXP,pet));pet.frozen=false;pet.levelMinutes=198;assert(!e.useItem(XITEM_EXP,pet));pet.levelMinutes=22;
 assert(e.claimExploration(pet)&&e.itemCount(XITEM_CARE)==2&&e.itemCount(XITEM_EXP)==7);assert(!e.claimExploration(pet));
 for(uint8_t i=0;i<3;i++){assert(e.startExploration(i,pet));assert(e.explorationMinutesLeft(pet)==(15U<<i));pet.lastSeenEpoch+=(15U<<i)*60;assert(e.claimExploration(pet));assert(e.itemCount(XITEM_EXP)==7+(i+1)*(i+2)/2);}
 roll=0;assert(e.startExploration(0,pet));pet.lastSeenEpoch+=900;assert(e.claimExploration(pet));assert(e.itemCount(XITEM_EXP)==14&&e.itemCount(XITEM_CARE)==3);
 e.challengeResult(true);e.challengeResult(true);e.challengeResult(false);assert(e.challengeStage()==2&&e.towerStreak()==0&&e.towerBest()==2);e.bossWin(T_FIRE);assert(e.itemCount(XITEM_EXP)==16&&e.totalTmCount()==5);e.rivalResult(true,pet);assert(e.itemCount(XITEM_EXP)==17);
 Combatant c;c.dex=1;for(auto &v:c.base)v=100;e.applyWeatherToCombatant(c,WEATHER_RAIN);for(auto v:c.base)assert(v==100);
 pet.ageMinutes=300;e.update(pet,true);assert(e.hasEvent());assert(!e.resolveEvent(1,pet,nullptr,0));assert(e.resolveEvent(0,pet,nullptr,0));pet.ageMinutes+=180;e.update(pet,true);assert(e.hasEvent());assert(e.resolveEvent(0,pet,nullptr,0));pet.ageMinutes+=180;e.update(pet,true);assert(!e.hasEvent());
 GameExtras restored;restored.begin();assert(restored.challengeStage()==2&&restored.itemCount(XITEM_EXP)==19&&restored.totalTmCount()==5);pet.ageMinutes+=180;restored.update(pet,true);assert(!restored.hasEvent());pet.lastSeenEpoch+=86400;restored.update(pet,true);assert(restored.hasEvent());
 // Exercise every possible initial exploration roll for each region. The old
 // map/chest probability greps in CI are no longer valid gameplay contracts.
 for(uint8_t region=0;region<3;++region){
   for(long r=0;r<100;++r){
     Preferences::data.clear(); GameExtras fresh;fresh.begin();
     Pet p2;p2.speciesId=1;p2.ageMinutes=100;p2.lastSeenEpoch=100*86400UL;
     roll=r;assert(fresh.startExploration(region,p2));
     assert(fresh.explorationMinutesLeft(p2)==(15U<<region));
     p2.lastSeenEpoch+=(15U<<region)*60;
     assert(fresh.claimExploration(p2));assert(fresh.itemCount(XITEM_EXP)==region+1);
     assert(!fresh.claimExploration(p2));
     if(region==0) assert(fresh.itemCount(XITEM_CARE)==(r<25));
     else if(region==1){assert(fresh.itemCount(XITEM_TRAIN)==(r<25&&r%2!=0));assert(fresh.itemCount(XITEM_IV)==(r<25&&r%2==0));}
     else {assert(fresh.itemCount(XITEM_SHINY)==(r<25&&r%10==0));assert(fresh.totalTmCount()==(r<25&&r%10!=0));}
   }
 }
 Preferences::data.clear(); GameExtras batch;batch.begin();Pet bp;bp.speciesId=1;bp.levelMinutes=190;bp.sleepLevelRemainder=17;bp.lastSeenEpoch=100*86400UL;batch.giveItem(XITEM_EXP,12);
 assert(batch.useExperienceCandy(bp,5)==4&&bp.level()==100&&batch.itemCount(XITEM_EXP)==8);
 assert(batch.useExperienceCandy(bp,255)==0);bp.levelMinutes=0;assert(batch.useExperienceCandy(bp,255)==8&&bp.level()==9);
 roll=99;assert(batch.startExploration(0,bp));bp.lastSeenEpoch+=900;batch.update(bp,true);assert(batch.itemCount(XITEM_EXP)==1&&!batch.claimExploration(bp));
 printf("PASS: batch XP cap, maximum use, auto exploration and no double reward.\n");
 printf("PASS: all 300 region/initial reward rolls, guaranteed EXP and no double claim.\n");
 printf("PASS: actual GameExtras legacy record migration, candy +1 and blocked states, all three expeditions and bonus, unified streak, generic TM, visual weather, two events/day and reboot persistence.\n");
}'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d);(p/'Arduino.h').write_text(arduino);(p/'Preferences.h').write_text(prefs);(p/'test.cpp').write_text(cpp)
 subprocess.run(['g++','-std=c++11','-I'+str(p),'-I'+str(root),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True)
