#!/usr/bin/env python3
"""Hand-authored 40x40 pixel egg art: new motifs, legacy silhouette and motion geometry.
No image generation, network access or original BIN needed. Reproducible from egg_themes.h.
"""
from pathlib import Path
import re, math
import numpy as np
from PIL import Image, ImageDraw
ROOT=Path(__file__).resolve().parents[1]
s=(ROOT/'egg_themes.h').read_text()
raw=s.split('EGG_THEME_PX[29][8][EGG_ART_BYTES] = {')[1].split('};')[0]
a=np.array([int(x,16) for x in re.findall(r'0x([0-9a-fA-F]{2})',raw)],dtype=np.uint8)
ref=np.stack([a&15,a>>4],axis=-1).reshape(29,8,40,40)[12]
# Palettes: shell light -> shadow (1..7), motif light -> shadow (8..12), outline, hatch glow.
COLORS=[
 ['fff5bb','ffe07a','ffd04c','f6ad29','dc8a20','bd6516','944013','ff8550','ed4628','cf2b1c','a72017','771b1b','481c16','ffe16a','fffbdc'],
 ['fff9ff','f4e9fc','e1d4f2','c9bbdf','b0a0cb','8b79aa','675b8b','fca3ed','ea62d6','d232bb','a82095','761a70','3b2055','ffdd83','fff9e9'],
 ['f6f7dc','e2e6c9','cad2aa','aeb98f','8e9b75','6e7e59','4f6044','a0ba62','74923e','57722b','3b5425','293e20','253021','ffe16a','fffbdc'],
 ['fffdf0','fff1d4','f4e0b7','e8cb99','d3b17d','b48c57','88633d','f2d7a7','e5c08b','caa16f','ad8254','805a38','503a26','ffe16a','fffbdc'],
]

def rgb565(h):
 r,g,b=bytes.fromhex(h);return ((r>>3)<<11)|((g>>2)<<5)|(b>>3)
def mask_pattern(t):
 im=Image.new('L',(40,40));d=ImageDraw.Draw(im)
 if t==0:
  # Saiyu: interlocking crimson cloud/meander, original warm gold shell.
  d.line([(13,6),(12,12),(20,12),(20,7),(24,7),(24,14),(29,14),(31,19),(35,19)],fill=1,width=4)
  d.line([(5,19),(13,19),(13,23),(8,23),(8,29),(14,29),(14,25),(20,25),(20,36)],fill=1,width=4)
  d.line([(20,18),(26,18),(26,23),(34,23)],fill=1,width=4)
  d.line([(31,35),(27,35),(27,29),(33,29)],fill=1,width=4)
 elif t==1:
  # Toho: scattered stepped sakura/cross flecks.
  for x,y,r in [(19,9,3),(10,15,3),(28,16,4),(21,22,3),(8,27,3),(30,28,3),(17,34,4),(32,35,2)]:
   d.rectangle((x-1,y-r,x+1,y+r),fill=1);d.rectangle((x-r,y-1,x+r,y+1),fill=1)
  d.rectangle((23,5,24,6),fill=1);d.rectangle((15,19,16,20),fill=1);d.rectangle((25,32,26,33),fill=1)
 elif t==2:
  # Godzilla: broad irregular olive camouflage, like the original green/white shell.
  for poly in [[(10,9),(16,7),(21,8),(21,11),(17,11),(17,14),(10,14)],[(28,11),(33,13),(34,21),(28,22),(24,19),(24,16),(28,16)],[(4,18),(10,17),(13,19),(20,19),(20,22),(16,23),(16,26),(7,26),(5,24)],[(18,27),(23,25),(29,25),(29,28),(34,28),(34,32),(28,32),(28,35),(21,35),(21,32),(17,32)],[(8,30),(12,30),(14,33),(12,37),(6,36)]]:
   d.polygon(poly,fill=1)
 else:
  # Monster Hunter: natural ivory egg with warm ochre mottling.
  for poly in [[(18,5),(23,5),(25,9),(22,12),(19,12),(17,9)],[(8,14),(12,12),(14,15),(13,19),(9,21),(7,18)],[(30,13),(34,16),(33,20),(29,21),(27,17)],[(13,25),(17,23),(19,26),(17,29),(13,30),(11,27)],[(26,30),(29,28),(33,30),(32,34),(29,36),(25,34)],[(19,35),(22,35),(24,38),(18,38)]]:
   d.polygon(poly,fill=1)
  for x,y in [(24,15),(11,23),(24,26),(7,29),(19,17),(15,32)]:d.point((x,y),fill=1)
 return np.asarray(im)>0

def base_art(t):
 m=ref[0]>0;p=mask_pattern(t);out=np.zeros((40,40),np.uint8)
 for y,x in zip(*np.where(m)):
  # distance to boundary using a discrete diamond, then directional shell lighting.
  dist=next((r for r in range(1,8) if any(not (0<=y+dy<40 and 0<=x+dx<40 and m[y+dy,x+dx]) for dy in range(-r,r+1) for dx in range(-r,r+1) if abs(dx)+abs(dy)==r)),8)
  if dist==1: out[y,x]=13;continue
  light=1.02-0.56*((x-13)/24)**2-0.48*((y-12)/30)**2
  light-=0.22*max(0,(x-19)/15)+0.16*max(0,(y-22)/16)
  light-=0.23 if dist==2 else 0.09 if dist==3 else 0
  highlight=((x-14)/4.8)**2+((y-12)/5.5)**2<1
  if p[y,x]:
   out[y,x]=8+int(np.clip(round((1-light)*4),0,4))
   if highlight:out[y,x]=8
  else:
   out[y,x]=1+int(np.clip(round((1-light)*6),0,6))
   if highlight:out[y,x]=1
  # Rim and underside: preserve the volume instead of flat fills.
  if dist==2 and (x>23 or y>27):out[y,x]=12 if p[y,x] else 7
 return out

def squash(base):
 # Nearest-neighbor transform in the existing grounded squash silhouette.
 src=Image.fromarray(base[5:39,4:35]);v=np.asarray(src.resize((34,29),Image.Resampling.NEAREST))
 out=np.zeros((40,40),np.uint8);out[10:39,3:37]=v
 # Use transformed sprite's own contour; transparent margins are unchanged.
 return out

def overlay(out,base_ref,stage_ref):
 out=out.copy();delta=base_ref!=stage_ref
 for y,x in zip(*np.where(delta)):
  q=int(stage_ref[y,x])
  if q in (14,15):out[y,x]=q
  elif q==13 and out[y,x]:out[y,x]=13
  elif q==1 and out[y,x]:out[y,x]=1
 return out

def shell(base):
 # Reuse exact old shell footprint, paint with new colors, dark jagged cut rim.
 out=np.zeros((40,40),np.uint8);m=ref[4]>0
 for y,x in zip(*np.where(m)):
  v=int(base[y,x])
  if not v:
   xx=min(30,max(9,x));yy=min(34,max(24,y));v=int(base[yy,xx]) or 5
  q=int(ref[4,y,x]);out[y,x]=13 if q in (12,13) else (1 if q==1 else v if v!=13 else 5)
 return out

def frames(t):
 b=base_art(t);q=squash(b)
 c1=overlay(b,ref[0],ref[1]);c2=overlay(b,ref[0],ref[2])
 f=[b,c1,c2,overlay(b,ref[0],ref[3]),shell(b),q,squash(c1),squash(c2)]
 return f

def main():
 allframes=[frames(t) for t in range(4)]
 out=['#pragma once','// R5: hand-authored ROM-inspired pixel art, 40x40 4bpp, low nibble first.','// Original group ordering and motion frame indices are unchanged.','static const uint16_t ROM_EGG_PAL[4][16]={']
 for c in COLORS:out.append('  {'+','.join(f'0x{v:04x}' for v in [0]+[rgb565(h) for h in c])+'},')
 out+=['};','static const uint8_t ROM_EGG_PX[4][8][800]={']
 for fs in allframes:
  out.append('  {')
  for fr in fs:
   flat=fr.flatten();packed=flat[::2]|(flat[1::2]<<4);out.append('    {')
   for k in range(0,800,20):out.append('      '+','.join(f'0x{x:02x}' for x in packed[k:k+20])+',')
   out.append('    },')
  out.append('  },')
 out+=['};','static_assert(sizeof(ROM_EGG_PX)==4u*8u*800u,"ROM egg frame geometry");','']
 (ROOT/'egg_rom_expansion.h').write_text('\n'.join(out))
if __name__=='__main__':main()
