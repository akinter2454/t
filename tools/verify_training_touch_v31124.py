#!/usr/bin/env python3
"""Compile the actual training router, timer and result/leave paths with host mocks."""
from pathlib import Path
import tempfile, subprocess, re
r=Path(__file__).resolve().parents[1]
s=(r/'TamaPoke.ino').read_text(); a=(r/'audio.cpp').read_text()
def fn(name):
 m=re.search(r'^(?:static )?void '+name+r'\([^\n;]*\) \{',s,re.M); assert m,name
 i=s.index('{',m.start()); end=i+1; depth=1
 while depth:
  depth+=(s[end]=='{')-(s[end]=='}');end+=1
 return s[m.start():end]
router=s[s.index('  if (gameOpen || sackOpen || spdOpen || hpOpen || trainingGesture) {'):s.index('  if (pressed && !wasPressed) {  // empieza el gesto')]
assert s.index('updateTrainingState(millis());')<s.index('  handleTouch();')
assert 'trainingPersistSafe = trainingClosed && !wasPressed && !trainingGesture' in s
assert 'playUiChirpDirect(effectVol)' in a
assert router.index('audioUiGestureStart();') < router.index('gameTap(x, y);') < router.index('audioTrainingPress();')
assert 'if (!gReady || !gScreenAwake || !gQ || !gBtnOn || !gBtnVol) return;' in a
assert (r/'firmware_source/TamaPoke.ino').read_text()==s
src=r'''#include <cstdint>
#include <cassert>
#include <cstdio>
static bool gameOpen,sackOpen,spdOpen,hpOpen,trainingGesture,wasPressed;
static uint32_t gameOverUntil,sackOverUntil,spdOverUntil,hpOverUntil,sackUntil,spdUntil,lastInteract,clockMs;
static int clicks,hits[4],grants[4],reacts,homeInputs,queued,ivGrants,shinyGrants;
static uint16_t sackHits=1,spdHits=1;
static uint8_t sackGain,spdGain,sackIvReward,spdIvReward,sackIvRewardCount,spdIvRewardCount;
static bool sackNewHi,spdNewHi,sackShinyBerryReward,spdShinyBerryReward;
static const int SFX_MEDAL=1,SFX_PLAY=2,SFX_LEVEL=3,SFX_DENY=4,DIGI_ANIM_TRAIN=1;
static uint32_t millis(){return clockMs;}
static void digiReact(int){++reacts;}
static void audioUiGestureStart(){}
static void audioTrainingPress(){++clicks;}
static void sfxPlay(int){}
static void queueTrainingPersist(){++queued;}
static struct {void beginBatch(){} void endBatch(bool){}} extras;
static struct {int strHi=0,spdHi=0;uint8_t trainStrength(int){++grants[1];return 1;}uint8_t trainSpeed(int){++grants[2];return 1;}} pet;
static uint8_t grantTrainingIvBerry(bool done,uint8_t &cnt){if(done)++ivGrants;cnt=5;return 1;}
static bool grantTrainingShinyBerry(bool done){if(done)++shinyGrants;return false;}
static void finishDefense(){++grants[0];gameOverUntil=clockMs?clockMs:1;}
static void finishVitality(){++grants[3];hpOverUntil=clockMs+3500;}
static void stepDefenseGauge(uint32_t){finishDefense();}
static void gameTap(int,int){++hits[0];} static void sackTap(){++hits[1];}
static void spdTap(int,int){++hits[2];} static void vitalityTap(int,int){++hits[3];}
'''+ '\n'.join(fn(n) for n in ('leaveGame','leaveSack','leaveSpeed','leaveVitality','finishSack','finishSpeed','updateTrainingState')) + '\nstatic void touch(bool pressed,int x=233,int y=233){\n'+router+r'''
 ++homeInputs;
}
int main(){
 bool *opens[]={&gameOpen,&sackOpen,&spdOpen,&hpOpen};uint32_t *overs[]={&gameOverUntil,&sackOverUntil,&spdOverUntil,&hpOverUntil};
 for(int k=0;k<4;++k){
  *opens[k]=true;*overs[k]=0;clockMs+=100;
  int c=clicks;touch(true);touch(true);assert(hits[k]==1&&clicks==c+1);touch(false);
  // Completed result: each screen, including centre and lower half of sack,
  // closes on the next fresh press, never grants again, and consumes release.
  *overs[k]=clockMs+3500;int oldGrants=grants[k],oldHome=homeInputs;
  touch(true,233,340);assert(!*opens[k]&&clicks==c+2&&grants[k]==oldGrants);
  touch(true);touch(false);assert(homeInputs==oldHome&&!trainingGesture&&!wasPressed);
 }
 // At the exact timer deadline the actual completion function runs once,
 // then the same press dismisses instead of scoring or losing the reward.
 for(int k=1;k<=2;++k){
  *opens[k]=true;*overs[k]=0;clockMs+=100; sackUntil=spdUntil=clockMs;
  int g=grants[k],v=ivGrants,q=queued;updateTrainingState(clockMs);updateTrainingState(clockMs);
  assert(grants[k]==g+1&&ivGrants==v+1&&queued==q+1&&*overs[k]);
  touch(true);touch(false);assert(!*opens[k]&&grants[k]==g+1);
 }
 // A press held over timer expiry must not auto-dismiss or leak into home.
 sackOpen=true;sackOverUntil=0;sackUntil=clockMs+100;touch(true);clockMs+=100;
 updateTrainingState(clockMs);touch(true);assert(sackOpen&&sackOverUntil);touch(false);touch(true);touch(false);assert(!sackOpen);
 puts("PASS: all four press-down paths, held finger/release isolation, immediate result exit, timed reward once, deadline and held-over-deadline cases");
}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d);(p/'test.cpp').write_text(src);subprocess.run(['g++','-std=c++11','-Wall','-Wextra',str(p/'test.cpp'),'-o',str(p/'test')],check=True);subprocess.run([str(p/'test')],check=True)
