#!/usr/bin/env python3
"""Host execution of production home movement, mirror renderer, and cue policy."""
from pathlib import Path
import re, tempfile, subprocess, shutil
from tamapoke_version import require_semver
r=Path(__file__).resolve().parents[1]
s=(r/'TamaPoke.ino').read_text(); a=(r/'audio.cpp').read_text(); p=(r/'pet.cpp').read_text(); i=(r/'i18n.cpp').read_text()
assert (r/'firmware_source/TamaPoke.ino').read_text()==s
assert (r/'.github/workflows/main.yml').read_bytes()==(r/'GITHUB_WORKFLOW_COPY.txt').read_bytes()
require_semver(r, "3.110.8")
n=lambda key: int(re.search(r'^#define '+key+r' (\d+)',s,re.M).group(1))
size,cy,rad=n('HOME_EGG_SIZE'),n('HOME_EGG_CY'),n('HOME_EGG_AURA_R')
assert cy-max(size//2,rad)>n('CARE_TAB_Y')+n('CARE_TAB_H')
assert cy+max(size//2,rad)<316
assert size==120 and size%40==0
assert 'gfx->fillCircle(CX, eggCy' not in s
for name in ('eggFrame','hatchFrame','shellFrame'):
 assert re.search(r'drawEggArt\(&'+name+r'[^;]+HOME_EGG_SIZE\);',s)
assert '"기분이 좋아요!"' in i and '"맛있대요!"' not in i
assert 'if (pet.eating()) return T(S_EATING);' in s
assert 'if (pet.showHeart()) return T(S_LIKES);' in s
assert 'if (!battleOpen) audioMusic(MUS_NONE)' in s
assert 'sfxPlay(SFX_LEVEL)' not in p and 'sfxPlay(SFX_MEDAL)' not in p
assert 'if (++eggTaps >= 3) { hatch(); sfxPlay(SFX_HATCH); }' in p
assert 'if (gUiActionSound ||' in a and 'gUiTapResolving && gVol) gUiActionSound = true' in a
assert 'xQueueCreate(1, sizeof(AudioCue))' in a
assert 'gSyn.allOff();\n        if (!gAmpOn)' in a
assert 'gSyn.allOff();\n        if (gScreenAwake && id==SFX_EAT) pump(24, 0)' in a
assert 'if (!gScreenAwake || !cueFresh(cue,millis())) continue;' in a
assert 'audioMusic(btlWon ? MUS_VICTORY' not in s
assert 'if (pmd.has(opposite)) { act=opposite; mirror=true; }' in s
assert 'homeFallbackMotion(millis(), mobile);' in s
assert 'y -= 6;  // saltito' not in s
motion=s[s.index('struct {\n  uint8_t mode = 0;'):s.index('// Same high-level home-screen scheduler')]
render=s[s.index('static uint16_t pmdSafeFrameMs('):s.index('\nvoid drawPmdActM(',s.index('static void drawPmdActImpl('))]
# The renderer uses the real PmdAct/PmdMon structs; no replacement pixel logic.
queue=a[a.index('struct AudioCue {'):a.index('static int16_t buf[')]
with tempfile.TemporaryDirectory() as d:
 q=Path(d); (q/'Arduino.h').write_text('#pragma once\n#include <stdint.h>\nclass String;\n')
 src=r'''#include <cassert>
#include <cmath>
#include <cstdint>
#include <algorithm>
#include <cstring>
#include "sdmon.h"
using std::fabs;
static long random(long n) { return n/2; }
'''+motion+r'''
static PmdMon pmd;
static const uint16_t INK_K=0x1234;
static uint16_t homePetNightColor(uint16_t c){return c;}
static uint16_t pix[100][100];
static void infoHomeBounds(int,int,int,int){}
static void canvasFillRectFast(int x,int y,int w,int h,uint16_t c){
 assert(x>=0&&y>=0&&x+w<=100&&y+h<=100);
 for(int yy=y;yy<y+h;yy++)for(int xx=x;xx<x+w;xx++)pix[yy][xx]=c;
}
'''+render+r'''
static const uint8_t SFX_TAP=0,SFX_EAT=1,SFX_HEART=3,SFX_HATCH=4,SFX_EVOLVE=5,SFX_BYE=8,SFX_FAINT=14,SFX_VICTORY=15,SFX_JOGRESS=18,SFX_DEFEAT=19,AUDIO_SELFTEST_ID=0xfe,AUDIO_TRAIN_TAP_ID=0xfd;
static uint32_t mockNow=0;static uint32_t millis(){return mockNow;}
static int gQ=1;static const int pdTRUE=1;
static bool pending=false;static uint8_t payload[16];
static void xQueueSendToFront(int, const void *p,int){if(!pending){memcpy(payload,p,8);pending=true;}}
static void xQueueOverwrite(int,const void*p){memcpy(payload,p,8);pending=true;}
static int xQueuePeek(int,void*p,int){if(!pending)return 0;memcpy(p,payload,8);return pdTRUE;}
'''+queue+r'''
static AudioCue pop(){assert(pending);AudioCue c;memcpy(&c,payload,sizeof(c));pending=false;return c;}
int main(){
 // Actual production motion: travel left/right, no overshoot, long-pause cap,
 // correct direction after rollover, wait at destination.
 for(int cycle=0;cycle<4;cycle++) {
   uint32_t now=0xfffffff0u+(uint32_t)cycle*10000u;
   float initial=beh.x;homeWalkBegin(now);float target=beh.targetX;
   assert((initial<233&&target>=282)||(initial>=233&&target<=184));
   assert(fabs(target-initial)>=49);
   for(int j=0;j<100&&beh.mode==1;j++){
     float before=beh.x;now+=100;homeWalkStep(now);
     assert(beh.faceRight == (target > before)); // original DGI artwork faces left; mirror iff moving right
     assert((target > before && beh.x > before) || (target < before && beh.x < before));
     assert(fabs(beh.x-before)<=6.51f);
     assert(beh.x>=145&&beh.x<=321);
   }
   assert(beh.x==target&&beh.mode==0&&(int32_t)(beh.until-now)>0);
 }
 homeWalkBegin(100);float before=beh.x;homeWalkStep(10000);assert(fabs(beh.x-before)<=7.81f);
 // Mirror the actual 2x scaled asymmetric indexed frame; verify exact
 // horizontal reflection and foot alignment, with no global renderer changes.
 static uint8_t frame[25];memset(frame,0xff,sizeof(frame));frame[1*5+1]=1;frame[2*5+2]=2;frame[3*5+3]=1;
 pmd.loaded=true;pmd.pal[1]=0x1111;pmd.pal[2]=0x2222;
 auto &ac=pmd.acts[PMD_IDLE];ac.w=5;ac.h=5;ac.frames=1;ac.base=5;ac.visL=1;ac.visR=4;ac.visT=1;ac.frameL[0]=1;ac.frameR[0]=4;ac.frameT[0]=1;ac.frameB[0]=4;ac.ms[0]=100;ac.data=frame;
 drawPmdActImpl(pmd,PMD_IDLE,50,80,0,true,false,2,false,true);
 uint16_t original[100][100];memcpy(original,pix,sizeof(pix));memset(pix,0,sizeof(pix));
 drawPmdActImpl(pmd,PMD_IDLE,50,80,0,true,false,2,true,true);
 for(int y=0;y<100;y++)for(int x=1;x<100;x++)assert(pix[y][x]==original[y][99-x]);
 assert(pix[79][47]==0x1111);for(int x=0;x<100;x++)assert(!pix[80][x]);
 // Exactly one pending event; tap cannot overwrite an action; repeat taps and
 // active duplicates cannot build a delayed queue. Expiration handles wrap.
 mockNow=100;queueCue(SFX_EAT);queueCue(SFX_TAP);assert(pop().id==SFX_EAT);
 queueCue(SFX_TAP);mockNow=120;queueCue(SFX_HEART);assert(pop().id==SFX_HEART);
 gActiveEffect=SFX_TAP;queueCue(SFX_TAP);mockNow+=10;queueCue(SFX_TAP);assert(pop().at==mockNow);
 gActiveEffect=SFX_HEART;queueCue(SFX_TAP);queueCue(SFX_HEART);assert(!pending);
 queueCue(SFX_EAT);assert(pop().id==SFX_EAT);gActiveEffect=0xff;
 assert(cueFresh({SFX_TAP,0xfffffff0u},100));assert(!cueFresh({SFX_TAP,100},451));
 assert(cueFresh({AUDIO_SELFTEST_ID,1},10000));
 queueCue(SFX_EVOLVE);queueCue(SFX_EAT);assert(pop().id==SFX_EVOLVE);
 queueCue(SFX_EAT);queueCue(SFX_HATCH);assert(pop().id==SFX_HATCH);
 queueCue(SFX_EAT);mockNow+=50;queueCue(SFX_EAT);assert(pop().at==mockNow-50);
 // Training clicks are short, latest-only, and never replace result cues.
 mockNow=1000;queueCue(AUDIO_TRAIN_TAP_ID);mockNow+=40;queueCue(AUDIO_TRAIN_TAP_ID);
 auto tap=pop();assert(tap.id==AUDIO_TRAIN_TAP_ID&&tap.at==1040);
 gActiveEffect=AUDIO_TRAIN_TAP_ID;queueCue(AUDIO_TRAIN_TAP_ID);assert(pop().id==AUDIO_TRAIN_TAP_ID);
 gActiveEffect=SFX_HATCH;queueCue(AUDIO_TRAIN_TAP_ID);assert(!pending);gActiveEffect=0xff;
 queueCue(SFX_HATCH);queueCue(AUDIO_TRAIN_TAP_ID);assert(pop().id==SFX_HATCH);
 queueCue(AUDIO_TRAIN_TAP_ID);queueCue(SFX_EAT);assert(pop().id==SFX_EAT);
 assert(cueFresh({AUDIO_TRAIN_TAP_ID,1000},1180));assert(!cueFresh({AUDIO_TRAIN_TAP_ID,1000},1181));
}
'''
 (q/'check.cpp').write_text(src)
 cc=shutil.which('g++') or shutil.which('c++');assert cc
 subprocess.run([cc,'-std=c++11','-Wall','-Wextra','-I'+str(q),'-I'+str(r),str(q/'check.cpp'),'-o',str(q/'check')],check=True)
 subprocess.run([str(q/'check')],check=True)
print('PASS: 120px egg / HUD clearance, elapsed-time walks, mirrored PMD renderer, one-slot audio policy, quiet passive events, touch text')
