#!/usr/bin/env python3
from pathlib import Path
import re, json, subprocess, tempfile
r=Path(__file__).resolve().parents[1]
s=(r/'pet.cpp').read_text();h=(r/'pet.h').read_text();ino=(r/'TamaPoke.ino').read_text();cs=(r/'care_slots.cpp').read_text()
assert '#define MINUTES_PER_LEVEL 2' in (r/'growth_clock.h').read_text()
assert 'pet.syncClock(e);' not in ino and cs.count('pet.syncClock(nowEpoch);')==1
assert s.count('applyOfflineMinutes(mins)')==2
assert 'if (!persistenceReady || offlineCatchup) return;' in s
assert 'uint32_t p = poops + awakeMins / 240UL;' in s
assert 'invalidateDigiSpriteCaches();\n    sdScanRegionArt(false);' in ino
assert 'if(!loadDigiSprite(id,wantedFrame))return false;' in ino
assert 'DigiSpriteCacheEntry digiCache[3]' in ino
assert 'if (beh.mode==1 && !pmd.has(PMD_WALKL) && !pmd.has(PMD_WALKR)) homeRest(now);' in ino
assert '#define CARE_SLOT_VERSION 7' in (r/'care_slots.h').read_text()
assert (r/'TamaPoke.ino').read_bytes()==(r/'firmware_source/TamaPoke.ino').read_bytes()
assert (r/'.github/workflows/main.yml').read_bytes()==(r/'GITHUB_WORKFLOW_COPY.txt').read_bytes()
func=s[s.index('void Pet::advanceGrowthMinute()'):s.index('void Pet::syncClock(')]
const='\n'.join(re.search(r'^#define '+n+r' .+$',h,re.M).group(0) for n in ['ENERGY_SLEEP_RECOVERY','ENERGY_AWAKE_DECAY_MINUTES','ENERGY_OVERWEIGHT_DECAY_MINUTES'])
cpp=r'''#include "digi_sprite_format.h"
#include "growth_clock.h"
#include <cassert>
#include <algorithm>
#include <cstdio>
'''+const+r'''
static uint8_t dropTo(uint8_t v,int d,int floor){return v>floor?std::max(floor,v-d):v;}
static uint8_t clamp100(int v){return std::min(100,std::max(0,v));}
static const int CER_NONE=0;
struct Pet{bool frozen=false,sleeping=false,starterPick=false,offlineCatchup=false,egg=false;int ceremony=0;uint32_t ageMinutes=0,levelMinutes=0;uint8_t sleepLevelRemainder=0,energy=100,fullness=100,joy=100,hygiene=100,weight=60,poops=0;int hatches=0;bool isEgg(){return egg;}void hatch(){assert(offlineCatchup);egg=false;hatches++;}static uint32_t migrateLegacyLevelMinutes(uint32_t n){return n/5;}void advanceGrowthMinute();uint32_t applyOfflineMinutes(uint32_t);};
'''+func+r'''
int main(){
 DigiSpriteHeader f; unsigned tested=0;
 for(unsigned id=0;id<606;id++) for(unsigned nf: {3u,15u}){
 uint8_t b[]={68,71,73,52,(uint8_t)id,23,2,(uint8_t)nf,48,48,(uint8_t)(id>>8)};
 assert(parseDigiSpriteHeader(b,11,11+nf*4608,id,23,2,f));
 assert(f.offset==11&&f.frames==nf&&f.transparent==1&&f.frameBytes()==4608);
 assert(!parseDigiSpriteHeader(b,11,11+nf*4608,id^256,23,2,f));
 assert(!parseDigiSpriteHeader(b,11,10+nf*4608,id,23,2,f));
 assert(!parseDigiSpriteHeader(b,11,11+nf*4608,id,24,2,f));++tested;
 }
 for(int version=1;version<=3;version++){uint8_t b[]={68,71,73,(uint8_t)(48+version),7,1,2,(uint8_t)(version==2?15:3),16,16};assert(parseDigiSpriteHeader(b,10,10+b[7]*512,7,1,2,f));assert(f.offset==10&&f.transparent==(version==3));}
 assert(digiResolveFrame(13,3)==0&&digiResolveFrame(2,3)==2&&digiResolveFrame(14,15)==14);
 Pet a;assert(a.applyOfflineMinutes(990)==990&&a.ageMinutes==990&&a.levelMinutes==198);
 Pet b;b.sleeping=true; b.applyOfflineMinutes(29);assert(b.levelMinutes==1&&b.sleepLevelRemainder==56);b.applyOfflineMinutes(1);assert(b.levelMinutes==2&&b.sleepLevelRemainder==0);
 Pet c;c.starterPick=true;c.egg=true;assert(c.applyOfflineMinutes(1000)==0&&c.ageMinutes==0&&c.hatches==0);
 Pet d;d.egg=true;d.applyOfflineMinutes(5);assert(d.ageMinutes==5&&d.hatches==1&&d.levelMinutes==0&&d.sleepLevelRemainder==24&&!d.offlineCatchup);
 Pet e;e.frozen=true;assert(e.applyOfflineMinutes(1000)==0&&e.ageMinutes==0&&e.levelMinutes==0);
 Pet g;assert(g.applyOfflineMinutes(40000)==20160&&g.poops==3&&g.fullness==15&&g.energy==20&&g.joy==15&&g.hygiene==15);
 printf("DGI4 %u valid headers + mismatch/size/edition rejection; DGI1/2/3 legacy; offline growth/freeze/egg/14-day cap PASS\\n",tested);
}'''
with tempfile.TemporaryDirectory() as t:
 p=Path(t);(p/'test.cpp').write_text(cpp);subprocess.run(['g++','-std=c++11','-Wall','-Wextra','-I'+str(r),str(p/'test.cpp'),'-o',str(p/'test')],check=True);subprocess.run([str(p/'test')],check=True)
# Verify converter actually serializes each ID in JS, not merely static text.
html=(r/'tools/Digimon-SD-Pack-Maker.html').read_text();js=html.split('<script>')[1].split('</script>')[0]
with tempfile.TemporaryDirectory() as t:
 p=Path(t)/'check.js';p.write_text('''const assert=require('assert');const el={add(){},files:[],checked:false};global.document={getElementById:()=>el};global.Option=function(){};\n'''+js+'''\nassert.equal(CAT.length,606);for(let i=0;i<CAT.length;i++){const h=dgiHeader(i,3);assert.equal(h[4]+256*h[10],i);assert.equal(h[5],CAT[i].v);const px=new Uint8Array(3*4608);assert.equal(validateDgi(cat(h,px),i,3).length,13835)};assert.equal(folderVersion('DMX/XB/Puttimon.zip'),25);assert.equal(DMX_SOURCE[458],DMX_SOURCE[563]);console.log('JS converter: 606 full ID headers + black pixel, XA/XB identity PASS');''');subprocess.run(['node',str(p)],check=True)
