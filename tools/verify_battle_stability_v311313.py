#!/usr/bin/env python3
"""Host regression: execute selected production navigation/touch functions.
Hardware, sound, combat resolution and SD I/O are stubbed in this fixture.
"""
from pathlib import Path
import os, re, subprocess, tempfile
root = Path(__file__).resolve().parents[1]
s = (root/"TamaPoke.ino").read_text()
def fn(name):
    m = re.search(r"(?m)^(?:static\s+)?[\w*& ]+\b"+re.escape(name)+r"\([^;{}]*\)\s*\{",s)
    assert m,name
    depth=1; i=m.end()
    while depth:
        if s[i]=="{": depth+=1
        elif s[i]=="}": depth-=1
        i+=1
    return s[m.start():i]
assert "startTrainerBattle" not in fn("startUnifiedChallenge")
assert "squadMask = 0;" in fn("startUnifiedChallenge")
assert "openLocalBattlePicker(idx, squadCapForRegion" in fn("onTap")
assert "btlOver" in fn("renderBattle")
assert fn("renderBattle").index("else if (btlOver)") < fn("renderBattle").index("else if (btlMsgCount)")
assert "BattleUi::switchCell(i)" in fn("battleTap") and "BattleUi::switchCell(i)" in fn("renderBattle")
assert "BattleUi::otherReady" in fn("btlResolve") and "BattleUi::otherReady" in fn("btlDoSwap")
assert "battleOpen" in fn("render") and fn("render").index("if (battleOpen)") < fn("render").index("if (pickOpen)")
assert "drawDigiListIcon(dex, shiny, visibleSlot" in fn("drawPickCell")
base=r'''
#include <cassert>
#include <cstdio>
#include <stdint.h>
#include <initializer_list>
#include "battle_ui_stability.h"
#define TRAINER_TEAM_MAX 6
#define TRAINER_COUNT 4
#define GYM_REGIONS 2
#define CARE_SLOT_COUNT 5
#define PARTY_SLOTS 6
#define BOX_SLOTS 48
#define UI_TAP_MIN 44
enum {SFX_TAP,SFX_DENY,CER_NONE=0,RIVSPEC_NONE=0,RIVSPEC_GIFT=1,RIVSPEC_TREASURE_RACE=2,MUS_NONE=0};
uint32_t millis(){return 100;}
bool petBadge=false; struct Pet{int ceremony=0; int speciesId=1; bool isEgg(){return false;} bool hasBadge(int,int,bool){return petBadge;}}pet;
struct Extras{uint32_t stage=0; int special=0,gifts=0; bool ready=true; uint32_t challengeStage(){return stage;} bool rivalReady(Pet&){return ready;} int rivalSpecial(){return special;} void claimRivalGift(){++gifts;special=0;} void dismissRivalSpecial(){special=0;}}extras;
bool pickOpen=false,battleOpen=false,partyOpen=false,boxOpen=false,gymOpen=false,bossOpen=false,towerOpen=false,rivalOpen=false,wildOpen=false,lanOpen=false,menuOpen=false,battleHubOpen=false,battleHubChallenges=false,gymPick=false,exploreOpen=false;
bool btlOver=false,btlWon=false,btlLink=false,btlLinkHost=false,btlRival=false,btlTower=false,btlBoss=false,btlWild=false,btlBossPhase2=false,btlHard=false,gymHard=false;
uint8_t btlRegion=0,btlMenu=0,btlMsgCount=0,btlRivalSpecial=0, wildCandidateLevel=7, pickRegion=0,gymRegion=0,pickPage=0,pickSourceTab=0,pickTrainer=0;
int8_t btlTrainer=0,btlSwapWho=-1; int16_t btlWildDex=0,wildCandidate=0;
uint32_t btlWinUntil=0,btlDexNewUntil=0;
bool pickUnifiedChallenge=false,pickHard=false,lanWantHost=true;
uint64_t squadMask=0, availableMask=0x7ff;
int starts=0,musicStops=0,frees=0;
bool localPickExists(uint8_t n){return (availableMask&(1ULL<<n))!=0;}
bool creatureHasArt(int){return true;} bool speciesHasArt(int){return true;}
struct PartyMon{int dex=1;bool empty(){return false;}};struct Party {PartyMon slots[PARTY_SLOTS],box[BOX_SLOTS];}party;
bool isCreatureId(int d){return d>0;} void sfxPlay(int){}
uint8_t squadCapForRegion(uint8_t,uint8_t,bool hard){return hard?2:6;}
void audioMusic(int){++musicStops;} void btlFreeSprites(){++frees;} void btlDoSwap(){btlSwapWho=-1;}
void startTrainerBattle(uint8_t idx,bool hard){++starts;battleOpen=true;btlTrainer=idx;btlHard=hard;btlRegion=pickRegion;}
void startBossBattle(){++starts;battleOpen=true;btlBoss=true;} void startRivalBattle(){++starts;battleOpen=true;btlRival=true;}
void startTowerBattle(){++starts;battleOpen=true;btlTower=true;} void startWildBattle(int16_t,uint8_t){++starts;battleOpen=true;btlWild=true;} void lanOffer(bool){}
static void openBattleHub(bool challenges=false);
static void openLocalBattlePicker(uint8_t mode,uint8_t cap);
'''
# Source-defined coordinates, not hand-transcribed constants.
for l in s.splitlines():
    if re.match(r"#define (PICK_(?!LAN\b|BOSS\b|WILD\b|TOWER\b|RIVAL\b)|PICK_LAN\b|PICK_BOSS\b|PICK_WILD\b|PICK_TOWER\b|PICK_RIVAL\b)",l): base+=l+"\n"
for name in ["pickCandidateLimit","pickExists","pickVisible","pickChosen","pickCandidates","localRosterAvailable","pickCap","pickDefault","openLocalBattlePicker","returnFromPicker","pickTap"]:
    base+=fn(name)+"\n"
base+= "struct ChallengeRoute { uint8_t mode,region,trainer; bool hard; };\n"
for name in ["nextChallenge","startUnifiedChallenge","openBattleHub","btlCanRetryNow","btlLeaveResultToHub","btlRetryCurrent"]:
    base+=fn(name)+"\n"
# Use the actual result dispatch portion of battleTap; in-battle actions tested separately.
base+=fn("battleTap").split("  if (btlLink && (btlLinkHost",1)[0]+"}\n"
base+=r'''
struct Mon{bool dead;bool fainted()const{return dead;}};
bool overlap(BattleResultRect a,BattleResultRect b){return a.x<b.x+b.w&&b.x<a.x+a.w&&a.y<b.y+b.h&&b.y<a.y+a.h;}
int main(){
  openBattleHub(); startUnifiedChallenge();
  assert(pickOpen&&!battleOpen&&pickTrainer==0&&pickChosen()==0&&starts==0);
  pickTap(PICK_GO_X+20,PICK_GO_Y+20);assert(!battleOpen&&starts==0);
  pickTap(PICK_X(0)+30,PICK_Y(0)+30);assert(pickChosen()==1);
  pickTap(PICK_TAB_X(1)+10,PICK_TAB_Y+10);pickTap(PICK_X(0)+20,PICK_Y(0)+20);assert(pickChosen()==2);
  pickTap(PICK_GO_X+20,PICK_GO_Y+20);assert(battleOpen&&!pickOpen&&starts==1);
  btlOver=true;btlWon=false;btlMsgCount=3;btlHard=true;btlRegion=1;
  battleTap(BattleUi::RETRY.x+10,BattleUi::RETRY.y+10);assert(!battleOpen&&pickOpen&&pickChosen()==0&&pickHard&&pickRegion==1&&starts==1);
  pickTap(PICK_X(0)+10,PICK_Y(0)+10);pickTap(PICK_X(1)+10,PICK_Y(1)+10);pickTap(PICK_X(2)+10,PICK_Y(2)+10);assert(pickChosen()==2);
  pickTap(PICK_GO_X+20,PICK_GO_Y+20);assert(starts==2&&battleOpen);
  btlWinUntil=1;btlWon=true;btlOver=true;
  battleTap(BattleUi::WIN_NEXT.x+15,BattleUi::WIN_NEXT.y+15);assert(!battleOpen&&pickOpen&&starts==2&&pickChosen()==0&&btlWinUntil==0);
  returnFromPicker(); extras.stage=4; startUnifiedChallenge();assert(pickTrainer==PICK_BOSS&&pickChosen()==0&&!battleOpen);
  pickTap(PICK_X(0)+10,PICK_Y(0)+10);pickTap(PICK_GO_X+20,PICK_GO_Y+20);assert(starts==2);
  pickTap(PICK_X(1)+10,PICK_Y(1)+10);pickTap(PICK_X(2)+10,PICK_Y(2)+10);pickTap(PICK_GO_X+20,PICK_GO_Y+20);assert(starts==3&&battleOpen&&btlBoss);
  btlOver=true;btlWon=true;btlMsgCount=3;
  battleTap(BattleUi::HUB_ONLY.x+30,BattleUi::HUB_ONLY.y+15);assert(!battleOpen&&battleHubOpen&&!btlBoss&&btlMsgCount==0);
  extras.stage=2;extras.special=RIVSPEC_GIFT;startUnifiedChallenge();assert(pickOpen&&extras.gifts==0&&pickTrainer==PICK_RIVAL);
  returnFromPicker();assert(extras.gifts==0);
  startUnifiedChallenge();pickTap(PICK_X(0)+20,PICK_Y(0)+20);pickTap(PICK_GO_X+20,PICK_GO_Y+20);assert(extras.gifts==1&&starts==4);
  btlLeaveResultToHub();extras.stage=0;petBadge=true;startUnifiedChallenge();assert(pickTrainer==PICK_TOWER&&pickCap()==6&&pickChosen()==0);
  pickTap(PICK_X(0)+20,PICK_Y(0)+20);pickTap(PICK_GO_X+20,PICK_GO_Y+20);assert(btlTower&&starts==5);
  btlOver=true;btlWon=true;assert(btlCanRetryNow());
  battleTap(BattleUi::RETRY.x+10,BattleUi::RETRY.y+10);assert(pickOpen&&!battleOpen&&pickTrainer==PICK_TOWER&&starts==5);
  returnFromPicker();btlWild=true;btlTrainer=-1;btlWildDex=12;btlOver=true;btlWon=false;battleOpen=true;
  battleTap(BattleUi::RETRY.x+10,BattleUi::RETRY.y+10);assert(wildCandidate==12&&pickTrainer==PICK_WILD&&!battleOpen);
  returnFromPicker();btlWild=true;btlOver=true;btlWon=true;battleOpen=true;btlDexNewUntil=500;btlMsgCount=2;
  battleTap(BattleUi::HUB_ONLY.x+10,BattleUi::HUB_ONLY.y+10);assert(battleHubOpen&&!battleOpen&&!wildOpen&&!btlDexNewUntil&&!btlMsgCount);
  assert(!overlap(BattleUi::RETRY,BattleUi::HUB));assert(!overlap(BattleUi::WIN_NEXT,BattleUi::WIN_HUB));
  assert(289+2*20+16<BattleUi::RETRY.y);assert(337+16<BattleUi::WIN_NEXT.y);
  for(int i=0;i<6;i++){auto a=BattleUi::switchCell(i);assert(a.contains(a.x+a.w/2,a.y+a.h/2));assert(a.y+a.h<=384);
    for(int j=0;j<6;j++)if(i!=j)assert(!overlap(a,BattleUi::switchCell(j)));}
  Mon team[6]={{false},{true},{true},{true},{true},{false}};
  assert(BattleUi::otherReady(team,6,5)==0);assert(BattleUi::otherReady(team,6,0)==5);
  team[0].dead=true;assert(BattleUi::otherReady(team,6,5)==-1);
  puts("PASS: actual picker/confirmation, gym retry and next, boss exact-three, rival gift on confirmation, tower next, wild retry/hub with message, 6 switch cells, previous living member, result geometry.");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    p=Path(tmp);(p/"check.cpp").write_text(base)
    subprocess.run(["g++","-std=c++11","-Wall","-Wextra","-fsanitize=address,undefined","-no-pie","-I",str(root),str(p/"check.cpp"),"-o",str(p/"check")],check=True)
    subprocess.run([str(p/"check")],check=True,env={**os.environ,"ASAN_OPTIONS":"detect_leaks=0"})
