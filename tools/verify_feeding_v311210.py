#!/usr/bin/env python3
"""Host test of real feedBerry and food-menu touch branch."""
from pathlib import Path
import subprocess,tempfile
r=Path(__file__).resolve().parents[1]
s=(r/'TamaPoke.ino').read_text();p=(r/'pet.cpp').read_text()
feed=p[p.index('void Pet::feedBerry('):p.index('void Pet::itemEatReaction()')]
a=s.index('  if (feedMenuUntil) {       // three berries');route=s[a:s.index('  if (careTabTap(x, y))',a)]
a=s.index('  // Classic one-tap food selector');drawing=s[a:s.index('  // dialogo "soltar?"',a)]
assert 'SPR_ICON_CANDY' not in drawing and 'feedCandy' not in s+p+(r/'pet.h').read_text()
assert all(f'feedMenuCenter({i})' in drawing for i in range(5))
src=r'''
#include <cstdint>
#include <cassert>
#include <cstdio>
#include "feed_menu_layout.h"
unsigned millis(){return 100;}
constexpr int CER_NONE=0,HEART_MS=500,EAT_ANIM_MS=1000,T_NONE=0,SFX_EAT=1,SFX_TAP=2;
int clamp100(int n){return n>100?100:n<0?0:n;}
struct Pet {int ceremony=0,fullness=0,joy=0,weight=0,bond=0,care=0,saved=0;unsigned heartUntil=0,eatUntil=0,careSaveDue=0;bool pendingSave=false;bool sleeping=false,egg=false,berryKnown=false;int favourite=1;
 bool isEgg(){return egg;}bool lovesBerry(uint8_t c){return c==favourite;}void addBond(int n){bond+=n;}void registerCare(){care++;}void save(){saved++;}void feedBerry(uint8_t color);
}pet;
struct Extras {int count=0;void recordDailyCare(Pet&){count++;}}extras;
unsigned feedMenuUntil=0;bool bagOpen=false;int bagTab=-1,bagPage=-1,tmPendingType=-1,tmPendingMove=-1,lastSfx=0;
void sfxPlay(int v){lastSfx=v;}
'''+feed+'\nvoid tap(int x,int y){\n'+route+'\n}\n'+r'''
int main(){
 for(int c=0;c<3;c++)for(int f=0;f<3;f++)for(int w=0;w<=100;w++){
  pet=Pet{};pet.favourite=f;pet.weight=w;pet.feedBerry(c);
  assert(pet.weight==clamp100(w+2));assert(pet.fullness==(c==f?35:25));assert(pet.joy==(c==f?10:0));assert(pet.bond==(c==f?2:0));assert(pet.saved==0&&pet.pendingSave&&pet.careSaveDue==1100&&pet.care==1&&pet.eatUntil==1100);
 }
 for(int mode=0;mode<3;mode++){pet=Pet{};pet.egg=mode==0;pet.sleeping=mode==1;pet.ceremony=mode==2;pet.feedBerry(1);assert(!pet.weight&&!pet.saved);feedMenuUntil=200;lastSfx=0;tap(feedMenuCenter(1),320);assert(!pet.weight&&!lastSfx&&!feedMenuUntil);}
 int inside=0;
 for(int y=0;y<466;y++)for(int x=0;x<466;x++){int slot=feedMenuSlot(x,y);if(slot<0)continue;inside++;assert(slot<5);assert((x-233)*(x-233)+(y-233)*(y-233)<233*233);}
 assert(inside==FEED_MENU_W*FEED_MENU_H);
 for(int i=0;i<5;i++){pet=Pet{};bagOpen=false;bagTab=-1;feedMenuUntil=200;lastSfx=0;tap(feedMenuCenter(i),320);assert(!feedMenuUntil);if(i<3){assert(pet.weight==2&&pet.saved==0&&pet.pendingSave&&!bagOpen&&lastSfx==SFX_EAT);}else{assert(!pet.weight&&bagOpen&&bagTab==i-3&&lastSfx==SFX_TAP);}}
 pet=Pet{};bagOpen=false;feedMenuUntil=99;lastSfx=0;tap(feedMenuCenter(0),320);assert(!pet.weight&&!lastSfx&&!feedMenuUntil);
 puts("PASS: 909 berry/weight combinations, inactive states, 5 touch routes, full round-panel bounds and expiry");
}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d);(p/'test.cpp').write_text(src)
 subprocess.run(['g++','-std=c++11','-Wall','-Wextra','-I'+str(r),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True)
