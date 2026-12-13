#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
// DGI4 appends the high ID byte at offset 10; old files remain readable.
struct DigiSpriteHeader {
  uint8_t w=0,h=0,frames=0,offset=0;
  uint16_t transparent=0;
  size_t frameBytes() const { return (size_t)w*h*2; }
};
inline bool parseDigiSpriteHeader(const uint8_t *h,size_t n,size_t size,uint16_t id,uint8_t version,uint8_t stage,DigiSpriteHeader &out){
  if(n<10)return false;
  bool dgi1=!memcmp(h,"DGI1",4),dgi2=!memcmp(h,"DGI2",4),dgi3=!memcmp(h,"DGI3",4),dgi4=!memcmp(h,"DGI4",4);
  if(!dgi1&&!dgi2&&!dgi3&&!dgi4)return false;
  if(h[4]!=(uint8_t)id || (dgi4 && (n<11 || h[10]!=(uint8_t)(id>>8))))return false;
  // Legacy metadata is historically inconsistent in some DMC packs; require
  // it for DMX (new slots) and all full-ID files, preserve old DMC/DMUL packs.
  if((dgi4||id>=458)&&(h[5]!=version||h[6]!=stage))return false;
  if((dgi1&&h[7]!=3)||(dgi2&&h[7]!=15)||(!dgi1&&!dgi2&&h[7]!=3&&h[7]!=15))return false;
  if(!((h[8]==16&&h[9]==16)||(h[8]==48&&h[9]==48)))return false;
  DigiSpriteHeader x; x.w=h[8];x.h=h[9];x.frames=h[7];x.offset=dgi4?11:10;x.transparent=(dgi3||dgi4)?1:0;
  if(size!=x.offset+x.frameBytes()*x.frames)return false;
  out=x;return true;
}
// 3-frame legacy sheets provide no documented action-specific art. Don't
// interpret attack/sleep frame numbers modulo 3 as unrelated poses.
inline uint8_t digiResolveFrame(uint8_t requested,uint8_t frames){
  return frames==3?(requested<=2?requested:0):requested%frames;
}
