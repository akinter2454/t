#!/usr/bin/env python3
from pathlib import Path
import re, shutil, subprocess, tempfile
ROOT=Path(__file__).resolve().parents[1]
s=(ROOT/'TamaPoke.ino').read_text(encoding='utf-8')
h=(ROOT/'egg_themes.h').read_text(encoding='utf-8')
assert (ROOT/'TamaPoke.ino').read_bytes()==(ROOT/'firmware_source/TamaPoke.ino').read_bytes()
assert (ROOT/'.github/workflows/main.yml').read_bytes()==(ROOT/'GITHUB_WORKFLOW_COPY.txt').read_bytes()
for token in ['#include "egg_themes.h"','eggMotionFrame(cracks, eggNow','eggThemeForSource(pet.eggSource, REGION_COUNT, REGION_ALL)','eggThemeSprite(uiEggThemeLast, compressed ? 7 : 3)','eggThemeSprite(uiEggThemeLast, 4)','eggMotionFrame(digiPet.eggTaps','uiEggTapAt = millis();\n    uiEggTapValid = true;\n    pet.eggTap();']:
 assert token in s,token
assert '#define SAVE_VERSION 2' in (ROOT/'save.h').read_text()
raw=h.split('EGG_THEME_PX[29][8][EGG_ART_BYTES] = {')[1].split('};')[0]
pix=bytes(int(x,16) for x in re.findall(r'0x([0-9a-fA-F]{2})',raw))
assert len(pix)==29*8*800
assert all(any(pix[i:i+800]) for i in range(0,len(pix),800))
colors=re.findall(r'0x[0-9a-fA-F]{4}',h.split('EGG_THEME_PAL[29][16] = {')[1].split('};')[0]);assert len(colors)==29*16
assert all(x in s for x in ["drawEggArt(&eggFrame", "drawEggArt(&hatchFrame", "drawEggArt(&shellFrame", "drawEggArt(&frame, CX - 60", "drawEggArt(&preview"] )
unique=set()
def bounds(p):
 vals=[(p[i//2]>>4 if i%2 else p[i//2]&15) for i in range(1600)]
 ys=[i//40 for i,v in enumerate(vals) if v];return min(ys),max(ys)
for t in range(29):
 f=[pix[(t*8+i)*800:(t*8+i+1)*800] for i in range(8)]
 for j in range(3):
  assert f[j]!=f[j+5],(t,j)
  assert bounds(f[j])[1]==bounds(f[j+5])[1],(t,j,'ground anchor')
  assert bounds(f[j+5])[0]>bounds(f[j])[0],(t,j,'squash height')
 unique.add((f[0],tuple(colors[t*16:t*16+16])))
assert len(unique)==29
# The two DMX themes are separate blocks. Their squat poses share the base anchor.
dx = (ROOT/'egg_dmx_themes.h').read_text(encoding='utf-8')
dx_raw = dx.split('DMX_EGG_PX[4][EGG_THEME_FRAMES][EGG_ART_BYTES] = {')[1].split('};')[0]
dx_pix = bytes(int(x,16) for x in re.findall(r'0x([0-9a-fA-F]{2})',dx_raw))
assert len(dx_pix) == 4*8*800
for theme in range(4):
 frames = [dx_pix[(theme*8+i)*800:(theme*8+i+1)*800] for i in range(8)]
 assert len(set(frames)) == 8 and all(any(f) for f in frames)
 for stage in range(3):
  tall, squat = bounds(frames[stage]), bounds(frames[stage+5])
  assert tall[1] == squat[1] and tall[0] < squat[0]
assert len({dx_pix[i*6400:i*6400+800] for i in range(4)}) == 4

# ROM-inspired redesigned eggs retain distinct stages and ground anchors.
rx=(ROOT/'egg_rom_expansion.h').read_text(encoding='utf-8')
rx_raw=rx.split('ROM_EGG_PX[4][8][800]={')[1].split('};')[0]
rx_pix=bytes(int(x,16) for x in re.findall(r'0x([0-9a-fA-F]{2})',rx_raw))
assert len(rx_pix)==4*8*800
for theme in range(4):
 frames=[rx_pix[(theme*8+i)*800:(theme*8+i+1)*800] for i in range(8)]
 assert len(set(frames))==8 and all(any(f) for f in frames)
 for stage in range(3):
  tall,squat=bounds(frames[stage]),bounds(frames[stage+5]);assert tall[1]==squat[1] and tall[0]<squat[0]

cc=shutil.which('g++') or shutil.which('c++');assert cc,'host C++ compiler required'
with tempfile.TemporaryDirectory() as d:
 p=Path(d);(p/'Arduino.h').write_text('#pragma once\n#include <stdint.h>\n')
 renderer=s[s.index('static void drawEggArt('):s.index('\n}\n',s.index('static void drawEggArt('))+3]
 (p/'check.cpp').write_text('''#include <cassert>
#include <initializer_list>
#include "egg_themes.h"
static uint16_t pixels[168][168];
static void canvasFillRectFast(int x,int y,int w,int h,uint16_t c){
 assert(x>=0&&y>=0&&x+w<=168&&y+h<=168);
 for(int yy=y;yy<y+h;yy++)for(int xx=x;xx<x+w;xx++)pixels[yy][xx]=c;
}
'''+renderer+'''
int main(){
 for(int rc : {8,11}) {
  for(int s=0;s<rc;s++) assert(eggThemeForSource(s,rc,rc-1)==(s==rc-1?10:s));
  for(int i=0;i<26;i++) assert(eggThemeForSource(rc+i,rc,rc-1)==11+i);
  assert(eggThemeForSource(255,rc,rc-1)==10);
 }
 for(unsigned c=0;c<4;c++){
  unsigned stage=c>2?2:c;
  assert(eggMotionFrame(c,1000,1000,true)==stage+5);
  assert(eggMotionFrame(c,1200,1000,true)==stage);
  assert(eggMotionFrame(c,1300,1000,true)==stage+5);
  assert(eggMotionFrame(c,1450,1000,true)==stage);
  assert(eggMotionFrame(c,20,0xfffffff0u,true)==stage+5);
  for(unsigned now=0;now<10000;now++) {unsigned f=eggMotionFrame(c,now,0,false);assert(f==stage||f==stage+5);}
 }
 for(unsigned t=0;t<EGG_THEME_COUNT;t++)for(unsigned f=0;f<8;f++){auto v=eggThemeSprite(t,f);assert(v.px&&v.pal);}
 assert(eggThemeSprite(255,255).px==eggThemeSprite(10,0).px);
 for(unsigned t=0;t<EGG_THEME_COUNT;t++)for(unsigned f=0;f<8;f++){
  auto v=eggThemeSprite(t,f);
  for(int size : {24,40,120,168}){
   for(auto &row:pixels)for(auto &px:row)px=0x0001;
   drawEggArt(&v,0,0,size);
   for(int y=0;y<size;y++)for(int x=0;x<size;x++){
    int sy=((y+1)*40-1)/size,sx=((x+1)*40-1)/size,p=sy*40+sx;
    unsigned idx=(v.px[p>>1]>>((p&1)*4))&15;
    assert(pixels[y][x]==(idx?v.pal[idx]:0x0001));
   }
  }
 }
}''')
 subprocess.run([cc,'-std=c++11','-Wall','-Wextra','-I'+str(p),'-I'+str(ROOT),str(p/'check.cpp'),'-o',str(p/'check')],check=True)
 subprocess.run([str(p/'check')],check=True)
print('PASS: 37 themes / 296 frames (40x40, 16 palette slots), three squash states, fixed anchors, both region layouts, timer rollover, C++11 header, source/workflow mirrors, actual renderer at 24/40/120/168px')
