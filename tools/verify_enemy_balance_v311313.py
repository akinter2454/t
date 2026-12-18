#!/usr/bin/env python3
"""Compile production difficulty/thumbnail headers, sweep bounds and verify integration routes."""
from pathlib import Path
import subprocess, tempfile
r=Path(__file__).resolve().parents[1]
ino=(r/'TamaPoke.ino').read_text()
battle=(r/'battle.cpp').read_text()
assert (r/'firmware_source/TamaPoke.ino').read_text()==ino
assert (r/'GITHUB_WORKFLOW_COPY.txt').read_bytes()==(r/'.github/workflows/main.yml').read_bytes()
assert '#define MAX_LEVEL 100' in (r/'growth_clock.h').read_text()
assert 'combatantFromEnemy(c, dex, lvl, iv)' in ino
assert 'm.level = lvl;' in battle and 'combatantFromParty(c, m);' in battle
assert 'foe.relearnFromLevel();' in battle and 'learnLvl = lvl > MAX_LEVEL ? MAX_LEVEL : lvl' in battle
for token in ('EnemyBalance::bossLevel(maxLv)','EnemyBalance::rivalLevel(maxLv,stage,i)',
              'EnemyBalance::towerLevel((uint8_t)highest, extras.towerStreak())',
              'EnemyBalance::rebaseWild(lvl,wildCandidateBase,base,wildCandidateRarity)',
              'EnemyBalance::gymLevel(t.team[0].level, btlTrainerTop, btlTrainerBase, hard)',
              'EnemyBalance::gymLevel(t.team[btlFoeAt].level, btlTrainerTop, btlTrainerBase, btlHard)',
              'drawPartyPokemonIcon(m.dex, x + 5, y + 7, 56, 56)',
              'drawPartyPokemonIcon(dex, x + 5, y + 5, 46, 46, !on)'):
    assert token in ino, token
assert ino.count('drawPartyPokemonIcon(m.dex, x + 5, y + 7, 56, 56)')==2
cpp=r'''
#include "enemy_balance.h"
#include "party_thumbnail.h"
#include <cassert>
#include <cstdio>
#include <vector>
#include <algorithm>
using namespace EnemyBalance;
int main(){
  assert(MAX_ENEMY_LEVEL==220);
  assert(clampLevel(99999)==220 && clampLevel(-99999)==1);
  assert(wildLevel(100,0,-2,0)==88 && wildLevel(100,0,3,0)==93);
  assert(wildLevel(100,1,-2,0)==98 && wildLevel(100,2,3,2)==115);
  assert(towerLevel(100,0)==95 && towerLevel(100,15)==113 &&
         towerLevel(100,65535)==150);
  assert(bossLevel(100)==112 && rivalLevel(100,0,0)==101 && rivalLevel(100,9,2)==111);
  assert(gymLevel(15,15,15,true)==15);
  assert(gymLevel(100,100,100,false)==100 && gymLevel(100,100,100,true)==110);
  assert(gymLevel(15,15,100,true)==99 && gymLevel(12,15,100,true)==96);
  for(int v=1;v<=100;++v){
    assert(bossLevel(v)>=v && bossLevel(v)<=112);
    for(int t=0;t<3;++t)for(int roll=-2;roll<=3;++roll)for(int stage=0;stage<=2;++stage){
      auto p=wildLevel(v,t,roll,stage);
      assert(p>=3&&p<=115&&rebaseWild(p,v,v,t)==p);
      if(v>=3&&v<100)assert(wildLevel(v+1,t,roll,stage)>=p);
      if(v>=5)assert(rebaseWild(p,v,100,t)==wildLevel(100,t,roll,stage));
    }
    for(int streak=0;streak<1000;++streak){
      auto lv=towerLevel(v,streak);assert(lv>=1&&lv<=150);
      assert(towerLevel(v,streak+1)>=lv);
    }
    for(int top=1;top<=100;++top) {
      for(bool hard:{false,true}) {
        assert(gymLevel(top,top,v,hard)>=top);
        if(v<100) assert(gymLevel(top,top,v+1,hard)>=gymLevel(top,top,v,hard));
      }
      assert(gymLevel(top,top,v,false)<=gymLevel(top,top,v,true));
    }
    for(int stage=0;stage<10;++stage)assert(rivalLevel(v,stage,0)>=1);
  }
  for(int ivCap=70;ivCap<=100;++ivCap){
    assert(training(100,ivCap)==0&&training(110,ivCap)==5&&training(220,ivCap)==60);
  }
  // Bounding boxes, colors, no overdraw; transparent padding and unusual aspect ratios.
  for(int sw: {1,4,12,31,75})for(int sh:{1,7,18,43,75}) {
    const int w=sw+4,h=sh+4;
    std::vector<uint8_t> a(7+w*h,255);
    a[0]=w;a[1]=h;a[2]=2;a[3]=0x34;a[4]=0x12;a[5]=0x78;a[6]=0x56;
    for(int y=2;y<2+sh;++y)for(int x=2;x<2+sw;++x)a[7+y*w+x]=(x+y)%2;
    for(int box:{46,56})for(bool sil:{false,true}){
      int l=999,t=999,r=-1,b=-1,count=0;
      bool ok=drawFittedPartyThumbnail(a.data(),10,20,box,box,sil,0xAAAA,
        [&](int x,int y,int w,int h,uint16_t c){
          assert(x>=10&&y>=20&&x+w<=10+box&&y+h<=20+box&&h==1);
          assert(sil?c==0xAAAA:(c==0x1234||c==0x5678));
          l=std::min(l,x);t=std::min(t,y);r=std::max(r,x+w);b=std::max(b,y+h);count+=w*h;
        });
      assert(ok&&std::max(r-l,b-t)==box&&count==(r-l)*(b-t));
      assert(abs((r-l)*sh-(b-t)*sw)<=std::max(sw,sh));
    }
  }
  uint8_t transparent[]={2,2,1,0,0,255,255,255,255};
  assert(!drawFittedPartyThumbnail(transparent,0,0,56,56,false,0,[](int,int,int,int,uint16_t){assert(false);}));
  puts("PASS: enemy-only cap, all 100 player levels, 100k tower floors, rarity/rebase, gym scaling, training caps; 100 fitted-render cases and transparent-only fallback.");
}
'''
with tempfile.TemporaryDirectory() as d:
    p=Path(d);(p/'test.cpp').write_text(cpp)
    subprocess.run(['g++','-std=c++11','-I'+str(r),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
    subprocess.run([str(p/'test')],check=True)
