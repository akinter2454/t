#!/usr/bin/env python3
"""Host checks of production bank, bulk-care time engine and source routing.
No ESP32/NVS hardware or physical display is emulated by this test.
"""
from pathlib import Path
import subprocess,tempfile
r=Path(__file__).resolve().parents[1]
# Reuse the same in-memory Preferences contract as the extras harness.
arduino='''#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <algorithm>
using std::min;using std::max;
inline void* ps_malloc(size_t n){return malloc(n);}
struct SerialType {void println(const char*){} template<class... A>void printf(const char*,A...){} };static SerialType Serial;
'''
prefs='''#pragma once
#include <map>
#include <string>
#include <vector>
#include <stdint.h>
#include <string.h>
class Preferences {public:
 static std::map<std::string,std::vector<uint8_t>> data;static bool failBank;
 bool begin(const char*,bool=false){return true;}
 bool isKey(const char*k){return data.count(k);}
 size_t getBytesLength(const char*k){return isKey(k)?data[k].size():0;}
 size_t getBytes(const char*k,void*out,size_t cap){auto n=getBytesLength(k);if(n>cap||!n)return 0;memcpy(out,data[k].data(),n);return n;}
 size_t putBytes(const char*k,const void*p,size_t n){if(failBank&&(!strcmp(k,"bankA")||!strcmp(k,"bankB")))return 0;auto b=(const uint8_t*)p;data[k]=std::vector<uint8_t>(b,b+n);return n;}
 uint8_t getUChar(const char*k,uint8_t def=0){uint8_t v;return getBytes(k,&v,1)==1?v:def;}
 size_t putUChar(const char*k,uint8_t v){return putBytes(k,&v,1);}
 bool getBool(const char*k,bool d=false){return getUChar(k,d)!=0;} size_t putBool(const char*k,bool v){return putUChar(k,v);}
};
'''
sd=r'''#pragma once
#include <cstdio>
#include <string>
#define FILE_READ "rb"
#define FILE_WRITE "wb"
struct File {FILE*f; explicit operator bool()const{return f!=0;} size_t size(){if(!f)return 0;long pos=ftell(f);fseek(f,0,SEEK_END);long n=ftell(f);fseek(f,pos,SEEK_SET);return n;} size_t read(void*p,size_t n){return f?fread(p,1,n,f):0;}size_t write(const void*p,size_t n){return f?fwrite(p,1,n,f):0;}void flush(){if(f)fflush(f);}void close(){if(f)fclose(f);f=0;}};
struct SDMock {bool fail=false; File open(const char*p,const char*m){return File{fail&&m[0]=='w'?nullptr:fopen(p+1,m)};}bool exists(const char*p){auto f=open(p,"rb");bool ok=!!f;f.close();return ok;}};static SDMock SD_MMC;
'''
full=(r/'party.cpp').read_text()
party=full.split('// Mirrors calcStat()')[0]+full[full.index('// A/B SD archive:'):]
for x in ['dex.h','moves.h','personality.h','digimon.h']:party=party.replace('#include "'+x+'"','')
party=party.replace('Party party;', '''static const int MOVE_COUNT=220;
static bool isCreatureId(int16_t d){return d>0&&d<3000;}
static bool isDigimonId(int16_t d){return d>=2000&&d<3000;}
static uint16_t digimonIndex(int16_t d){return d-2000;}
static int16_t canonicalizeRetiredVariant(int16_t d){return d;}
static bool digimonMovesNeedRefresh(const uint8_t*){return false;}
static void digimonDefaultMoves(uint16_t,uint8_t,uint8_t,uint8_t,uint8_t,uint8_t,uint8_t*){}
std::map<std::string,std::vector<uint8_t>> Preferences::data;bool Preferences::failBank=false;
Party party;''')
# Bank migration uses actual legacy v1 header + CRC and old slot count. Tests real
# decode, save, new capacity, restart, corruption, raw legacy and failed writes.
bank=party+r'''
#include <cassert>
int main(){
 Preferences p;p.putUChar("pmflgv",1);p.putUChar("digbmv",2);
 PartyMon old[PARTY_SLOTS+LEGACY_BOX_SLOTS];
 for(unsigned i=0;i<sizeof(old)/sizeof(old[0]);++i){old[i].dex=i+1;old[i].level=i+10;old[i].flags=(i%3==0)?PMON_LOCKED:0;old[i].shiny=i%2;old[i].ivHp=17;old[i].trHp=12;snprintf(old[i].nick,sizeof(old[i].nick),"mon%u",i);}
 SafeBankRecord rec{};rec.magic=BANK_MAGIC;rec.version=1;rec.payloadLen=LEGACY_PAYLOAD;rec.sequence=7;memcpy(rec.payload,old,LEGACY_PAYLOAD);
 size_t n=offsetof(SafeBankRecord,payload)+LEGACY_PAYLOAD+4;uint32_t crc=bankCrc((uint8_t*)&rec,n-4);memcpy((uint8_t*)&rec+n-4,&crc,4);p.putBytes("bankB",&rec,n);
 Party q;q.begin();assert(q.count()==6&&q.boxCount()==18);for(int i=0;i<6;++i){assert(q.slots[i].dex==old[i].dex&&q.slots[i].level==old[i].level&&q.slots[i].flags==old[i].flags);}
 for(int i=0;i<18;++i){assert(q.box[i].dex==old[i+6].dex&&q.box[i].level==old[i+6].level&&q.box[i].shiny==old[i+6].shiny&&strcmp(q.box[i].nick,old[i+6].nick)==0);}
 assert(q.save());assert(p.getBytesLength("bankA")==n); // compact record until expansion used
 PartyMon m;m.dex=2020;m.level=42;m.flags=PMON_LOCKED;
 assert(q.boxAdd(m)&&q.boxCount()==19);Party a;a.begin();assert(a.box[18].dex==2020&&a.box[18].locked());
 for(int i=19;i<48;++i){m.dex=2030+i;assert(a.boxAdd(m));}assert(a.boxCount()==48&&!a.boxAdd(m));
 Party b;b.begin();assert(b.boxCount()==48&&b.box[47].dex==2077);
 Preferences::failBank=true;auto orig=b.box[47];auto prior=b.slots[1];assert(!b.swapPartyBox(1,47)&&b.slots[1].dex==prior.dex&&b.box[47].dex==orig.dex);assert(!b.boxReleaseAt(47)&&b.box[47].dex==orig.dex);assert(!b.replaceAt(1,m)&&b.slots[1].dex==prior.dex);Preferences::failBank=false;
 assert(!b.replaceAt(0,m));assert(b.swapPartyBox(1,47));Party c;c.begin();assert(c.slots[1].dex==orig.dex&&c.box[47].dex==prior.dex);
 // Damage latest bank; recover previous complete transaction rather than splice slots.
 uint32_t sa=0,sb=0;PartyMon pp[PARTY_SLOTS],bb[BOX_SLOTS];bool va=decodeBank(p,"bankA",pp,bb,sa),vb=decodeBank(p,"bankB",pp,bb,sb);assert(va&&vb);
 auto latest=seqNewer(sa,sb)?"bankA":"bankB";Preferences::data[latest].back()^=1;Party d;d.begin();assert(d.boxCount()==48&&d.box[47].dex==orig.dex&&d.slots[1].dex==prior.dex);
 // Raw portable backup format (no safe journal) from v3.112.18 and expanded v3.113.5.
 Preferences::data.erase("bankA");Preferences::data.erase("bankB");p.putBytes("party",old,sizeof(PartyMon)*6);p.putBytes("box",old+6,sizeof(PartyMon)*18);Party e;e.begin();assert(e.boxCount()==18&&e.box[17].dex==24);
 Preferences::data.erase("bankA");Preferences::data.erase("bankB");p.putBytes("party",c.slots,sizeof(c.slots));p.putBytes("box",c.box,sizeof(c.box));Party f;f.begin();assert(f.boxCount()==48&&f.box[47].dex==prior.dex&&f.slots[1].dex==orig.dex);
 printf("PASS: production Party legacy/raw migration and 48-slot recovery; PartyMon=%zu bytes\n",sizeof(PartyMon));
 assert(f.beginStorage(true)&&f.storageCapacity()==2048&&f.storageCount()==54);
 for(uint16_t i=54;i<2048;i++){PartyMon a;a.dex=2020;a.level=42;a.ivHp=17;f.storageAt(i)=a;}assert(f.save()&&f.storageCount()==2048&&!f.storageAdd(m));
 Party big;big.begin();assert(big.beginStorage(true)&&big.storageCount()==2048&&big.storageAt(2047).level==42);assert(big.storageToggleFavorite(2047)&&big.storageAt(2047).favorite());assert(big.storageSwapTeam(1,2047)&&big.slots[1].dex==2020&&big.slots[1].favorite());
 SD_MMC.fail=true;auto copy=big.storageAt(256);assert(!big.storageRelease(256)&&big.storageAt(256).dex==copy.dex);SD_MMC.fail=false;
 assert(big.storageRelease(256)&&big.storageCount()==2047);Party round;round.begin();assert(round.beginStorage(true)&&round.storageCount()==2047&&round.storageAt(256).empty());
 auto path=archivePath((round.storageSequence()&1)!=0);FILE*bad=fopen(path+1,"r+b");assert(bad);fseek(bad,-1,SEEK_END);int v=fgetc(bad);fseek(bad,-1,SEEK_END);fputc(v^1,bad);fclose(bad);Party recovered;recovered.begin();assert(recovered.beginStorage(true)&&recovered.storageCount()==2048);
 Party noSD;noSD.begin();assert(!noSD.beginStorage(false)&&!noSD.storageWritable()&&!noSD.storageAdd(m));
 printf("PASS: 2048-slot SD migration, full capacity, high indices, favorite, swap, write failure, damaged latest snapshot recovery, missing SD write protection\n");
}
'''
# Compare the actual production parked advance with the original offline Pet
# function body, using the same pure stat/time methods on the host.
care=(r/'care_slots.cpp').read_text();start=care.index('static uint8_t parkedDrop');end=care.index('uint8_t CareSlots::applyAllCare',start)
pet=(r/'pet.cpp').read_text();a=pet.index('uint32_t Pet::applyOfflineMinutes(');b=pet.index('\n}',a)+2
engine=pet[a:b]
pre=r'''
#include "growth_clock.h"
#include <cstdint>
#include <cassert>
#include <cstdio>
#define ENERGY_SLEEP_RECOVERY 10
#define ENERGY_AWAKE_DECAY_MINUTES 15
#define ENERGY_OVERWEIGHT_DECAY_MINUTES 30
#define CER_NONE 0
static uint8_t dropTo(uint8_t v,uint8_t d,uint8_t fl){return v<=fl?v:(v-fl>d?v-d:fl);}
static uint8_t clamp100(int x){return x>100?100:x<0?0:x;}
struct CareSnapshot {uint32_t ageMinutes=0,levelMinutes=0;uint8_t sleepLevelRemainder=0,sleeping=0,energy=0,fullness=0,joy=0,hygiene=0,weight=0,poops=0;};
struct Pet:CareSnapshot {bool starterPick=false,frozen=false,offlineCatchup=false;int ceremony=0;bool isEgg(){return false;}void hatch(){} static uint32_t migrateLegacyLevelMinutes(uint32_t a){return a/10*2+(a%10)*2/10;}void advanceGrowthMinute(){GrowthClock::advance(levelMinutes,sleepLevelRemainder,1,sleeping);}uint32_t applyOfflineMinutes(uint32_t);};
'''
ctest=pre+engine+'\n'+care[start:end]+r'''
int main(){unsigned checks=0;for(int sleeping=0;sleeping<2;++sleeping)for(int age=0;age<30;++age)for(int weight=0;weight<=100;weight+=10)for(int mins: {0,1,6,29,30,240,2880,20161}){
 Pet p;p.ageMinutes=age;p.levelMinutes=age*2;p.sleepLevelRemainder=23;p.sleeping=sleeping;p.energy=83;p.fullness=72;p.joy=69;p.hygiene=92;p.weight=weight;p.poops=1;
 CareSnapshot s=p;s.sleepLevelRemainder=GrowthClock::encode(p.sleepLevelRemainder);p.applyOfflineMinutes(mins);advanceParkedCare(s,mins);
 assert(s.ageMinutes==p.ageMinutes&&s.levelMinutes==p.levelMinutes&&GrowthClock::decode(s.sleepLevelRemainder)==p.sleepLevelRemainder&&s.energy==p.energy&&s.fullness==p.fullness&&s.joy==p.joy&&s.hygiene==p.hygiene&&s.weight==p.weight&&s.poops==p.poops);++checks;
 }printf("PASS: %u parked care/offline stat and fractional growth comparisons\n",checks);}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d);(p/'Arduino.h').write_text(arduino);(p/'Preferences.h').write_text(prefs);(p/'SD_MMC.h').write_text(sd)
 for name,src in [('bank',bank),('care','#include <initializer_list>\n'+ctest)]:
  (p/(name+'.cpp')).write_text(src);subprocess.run(['g++','-std=c++11','-I'+str(p),'-I'+str(r),str(p/(name+'.cpp')),'-o',str(p/name)],check=True);subprocess.run([str(p/name)],check=True,cwd=p)
ino=(r/'TamaPoke.ino').read_text()
assert 'PICK_LOCAL_COUNT <= 64' in ino and 'uint64_t squadMask' in ino
assert 'eggChooseOpen=true;rpickPage=0;' in ino and 'digiGoalFindNext' in ino
assert 'first[DIGI_SPECIES_CAP]' in ino and 'queue[DIGI_SPECIES_CAP]' in ino
assert 'careSlots.applyAllCare(pet,rtcEpoch(),action)' in ino
assert 'extras.useItems(bagBulkId,pet,bagBulkOption,limits[i])' in ino
print('PASS: integration routing source guards (not full UI execution)')

# Compile the real BFS with a separate-TU external catalog count, as on Arduino.
a=ino.index('static int16_t digiGoalFindNext(');b=ino.index('static void digiGoalHint(',a)
goal="""#include <stdint.h>
#include <cassert>
#include <cstdio>
extern const uint16_t DIGI_SPECIES_COUNT;static const uint16_t DIGI_SPECIES_CAP=2048;
struct DigiGoalEdge{uint16_t target;}; uint8_t digimonGoalEdges(uint16_t i,DigiGoalEdge*out,uint8_t){if(i==0){out[0].target=1;out[1].target=2;return 2;}if(i==2){out[0].target=3;return 1;}if(i==3){out[0].target=4;return 1;}if(i==4){out[0].target=0;return 1;}return 0;}
"""+ino[a:b]+"""
int main(){assert(digiGoalNext(0,4)==2&&digiGoalNext(2,4)==3&&digiGoalNext(1,4)==-1&&digiGoalNext(0,5)==-1&&digiGoalNext(4,4)==4&&digiGoalNext(8,0)==-1);puts(\"PASS: actual goal route function, external count, branching, cycle, unreachable, bounds\");}
"""
with tempfile.TemporaryDirectory() as d:
 p=Path(d);(p/'goal.cpp').write_text(goal);(p/'count.cpp').write_text('#include <stdint.h>\nextern const uint16_t DIGI_SPECIES_COUNT=6;')
 subprocess.run(['g++','-std=c++11',str(p/'goal.cpp'),str(p/'count.cpp'),'-o',str(p/'goal')],check=True);subprocess.run([str(p/'goal')],check=True)
