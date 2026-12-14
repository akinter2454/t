#!/usr/bin/env python3
"""Compile the entire production audio.cpp and synth with host I2S/RTOS mocks.
Optional --pcm DIR writes actual effect PCM and a battle timing capture.
"""
from pathlib import Path
import subprocess, tempfile, sys
r=Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as d:
 p=Path(d)
 (p/'Arduino.h').write_text(r'''#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <cstdio>
#include <vector>
#include <cassert>
using QueueHandle_t=void*;using SemaphoreHandle_t=void*;using TaskHandle_t=void*;using BaseType_t=int;
static const int pdTRUE=1,pdPASS=1,OUTPUT=1,LOW=0,HIGH=1;
static uint32_t hostMs; static bool pending; static unsigned char msg[32];static size_t qSize; static bool amp; static bool stopOnEmpty=true;
struct Stop{};
inline uint32_t millis(){return hostMs;}
inline void delay(uint32_t n){hostMs+=n;}
inline void pinMode(int,int){} inline void digitalWrite(int,int v){amp=v;}
inline int pdMS_TO_TICKS(int n){return n;}
inline void* xQueueCreate(int,size_t s){qSize=s;return (void*)1;}
inline int xQueuePeek(void*,void* v,int){if(!pending)return 0;memcpy(v,msg,qSize);return 1;}
inline int xQueueOverwrite(void*,const void* v){memcpy(msg,v,qSize);pending=true;return 1;}
inline int xQueueSendToFront(void* q,const void* v,int){if(pending)return 0;return xQueueOverwrite(q,v);}
inline int xQueueReceive(void*,void* v,int n){if(!pending){if(stopOnEmpty)throw Stop{};hostMs+=n;return 0;}memcpy(v,msg,qSize);pending=false;return 1;}
inline void xQueueReset(void*){pending=false;} inline void vQueueDelete(void*){}
inline void* xSemaphoreCreateMutex(){return (void*)1;} inline int xSemaphoreTake(void*,int){return 1;} inline void xSemaphoreGive(void*){}
inline int xTaskCreatePinnedToCore(void(*)(void*),const char*,int,void*,int,void**,int){return 1;}
struct SerialType{void println(const char*){} template<class... A>void printf(const char*,A...){} };static SerialType Serial;
''')
 (p/'Wire.h').write_text(r'''#pragma once
struct WireType{void beginTransmission(int){} void write(int){} int endTransmission(bool=true){return 0;} void requestFrom(int,int){} bool available(){return true;} int read(){return 0;}}; static WireType Wire;
''')
 (p/'Preferences.h').write_text(r'''#pragma once
struct Preferences{void begin(const char*,bool){} void end(){} bool getBool(const char*,bool x){return x;} unsigned char getUChar(const char*,unsigned char x){return x;} void putBool(const char*,bool){} void putUChar(const char*,unsigned char){} };
''')
 (p/'ESP_I2S.h').write_text(r'''#pragma once
#include "Arduino.h"
static const int I2S_MODE_STD=0,I2S_DATA_BIT_WIDTH_16BIT=0,I2S_SLOT_MODE_STEREO=0,I2S_STD_SLOT_BOTH=0;
static std::vector<int16_t> samples; static void (*writeHook)()=nullptr; static size_t maxWrite=0; static unsigned zeroWrites=0; static unsigned writeCalls=0;
struct I2SClass{void setPins(int,int,int,int,int){} bool begin(int,int,int,int,int){return true;} size_t write(uint8_t* p,size_t bytes){++writeCalls;if(zeroWrites){--zeroWrites;return 0;}if(maxWrite&&bytes>maxWrite)bytes=maxWrite;assert(bytes%4==0);for(size_t i=0;i<bytes;i+=4){int16_t a,b;memcpy(&a,p+i,2);memcpy(&b,p+i+2,2);assert(a==b);samples.push_back(a);}hostMs+=bytes/64;if(writeHook)writeHook();return bytes;}};
''')
 (p/'check.cpp').write_text(r'''#include "audio.cpp"
#include <algorithm>
#include <cstdlib>
#include <string>
static void drain(){try{audioTask(nullptr);}catch(const Stop&){} }
static void reset(){samples.clear();pending=false;gActiveEffect=0xff;gScreenAwake=true;gOn=true;gBtnOn=true;gVol=7;gBtnVol=8;gAmpOn=true;gMusic=MUS_NONE;gSyn.allOff();writeHook=nullptr;maxWrite=0;zeroWrites=0;writeCalls=0;}
static void dump(const char* dir,const char* name){if(!dir)return;std::string path=std::string(dir)+"/"+name+".pcm";FILE* f=fopen(path.c_str(),"wb");assert(f);fwrite(samples.data(),2,samples.size(),f);fclose(f);}
static bool sound(){return std::any_of(samples.begin(),samples.end(),[](int16_t v){return v!=0;});}
static void nextTap(){queueCue(SFX_TAP);writeHook=nullptr;}
static void nextTrainingTap(){queueCue(AUDIO_TRAIN_TAP_ID);writeHook=nullptr;}
static void muteScreen(){gScreenAwake=false;writeHook=nullptr;}
static void defeatNow(){audioMusic(MUS_NONE);sfxPlay(SFX_DEFEAT);writeHook=nullptr;}
static size_t musicTarget=0;
static void stopMusicCapture(){if(samples.size()>=musicTarget){gMusic=MUS_NONE;throw Stop{};}}
int main(int argc,char**argv){const char* dir=argc>1?argv[1]:nullptr;audioBegin();assert(gReady&&gQ);
 for(int id=0;id<SFX_COUNT;id++){reset();if(battleTransient(id))gMusic=MUS_BATTLE;sfxPlay(id);drain();assert(sound());if(id==SFX_TAP)assert(samples.size()==(110+24)*16);if(id==SFX_EAT){assert(samples.size()==(105+24)*16);assert(SFX[SFX_EAT].n==SFX[SFX_PLAY].n&&SFX[SFX_EAT].mix==SFX[SFX_PLAY].mix&&SFX[SFX_EAT].len==SFX[SFX_PLAY].len);}int peak=0;for(auto v:samples)peak=std::max(peak,std::abs((int)v));assert(peak<32767);char name[24];snprintf(name,sizeof(name),"sfx%02d",id);dump(dir,name);printf("SFX %02d: %zu samples, peak %d\n",id,samples.size(),peak);}
 for(uint8_t vol=1;vol<=10;vol++){
   reset();gVol=vol;sfxPlay(SFX_EAT);drain();auto eat=samples;
   reset();gVol=vol;sfxPlay(SFX_PLAY);drain();auto forward=samples;
   assert(eat.size()==(105+24)*16&&eat.size()==forward.size());
   assert(eat!=forward);
   std::reverse(forward.begin(),forward.begin()+105*16);
   assert(eat==forward); // every sample including unchanged silent tail
 }
 reset();audioTrainingPress();drain();assert(sound()&&samples.size()==(42+24)*16);dump(dir,"training");

 // Reference v3.112.16 oscillator: old frequency, phase, amplitude and envelope.
 auto referenceNote=[](std::vector<int16_t>& out,uint16_t hz,int ms,uint8_t vol){
   const int count=ms*16; const uint32_t step=(uint32_t)(((uint64_t)hz<<32)/16000); uint32_t phase=0;
   for(int pos=0;pos<count;pos++){int v=0;if(hz&&vol){v=(phase&0x80000000u)?-850*vol:850*vol;if(pos<24)v=v*pos/24;else if(pos>count-40)v=v*(count-pos)/40;phase+=step;}out.push_back((int16_t)v);}
 };
 for(uint8_t vol=1;vol<=10;vol++){
   std::vector<int16_t> button,training;
   referenceNote(button,720,42,vol);referenceNote(button,0,8,vol);referenceNote(button,1020,52,vol);referenceNote(button,0,8,vol);referenceNote(button,0,24,0);
   referenceNote(training,940,42,vol);referenceNote(training,0,24,0);
   reset();gBtnVol=vol;sfxPlay(SFX_TAP);drain();assert(samples==button);
   reset();gBtnVol=vol;audioTrainingPress();drain();assert(samples==training);
   reset();gBtnVol=vol;maxWrite=64;zeroWrites=2;sfxPlay(SFX_TAP);drain();assert(samples==button);
   reset();gBtnVol=vol;maxWrite=64;zeroWrites=2;audioTrainingPress();drain();assert(samples==training);
 }
 reset();audioTrainingPress();drain();auto trainingNormal=samples;
 reset();audioTrainingPress();writeHook=nextTrainingTap;drain();assert(samples.size()==trainingNormal.size()*2);assert(std::equal(trainingNormal.begin(),trainingNormal.end(),samples.begin()));assert(std::equal(trainingNormal.begin(),trainingNormal.end(),samples.begin()+trainingNormal.size()));
 reset();gAmpOn=false;audioTrainingPress();drain();assert(samples.size()==320+trainingNormal.size());assert(std::equal(trainingNormal.begin(),trainingNormal.end(),samples.begin()+320));

 // Partial writes and zero-progress retries must preserve the full chirp.
 reset();sfxPlay(SFX_TAP);drain();auto normal=samples;
 reset();maxWrite=64;zeroWrites=2;sfxPlay(SFX_TAP);drain();assert(samples==normal&&writeCalls>30);
 reset();sfxPlay(SFX_TAP);writeHook=nextTap;drain();assert(samples.size()==normal.size()*2);assert(std::equal(normal.begin(),normal.end(),samples.begin()));assert(std::equal(normal.begin(),normal.end(),samples.begin()+normal.size()));
 reset();gMusic=MUS_BATTLE;queueCue(SFX_TAP);audioMusic(MUS_NONE);drain();assert(samples==normal);
 reset();zeroWrites=100;assert(!writePcmBlock(buf,32)&&writeCalls==3);
 reset();gVol=0;sfxPlay(SFX_EAT);assert(!pending);audioUiGestureStart();sfxPlay(SFX_EAT);audioUiPress();drain();assert(sound());
 reset();gBtnOn=false;audioTrainingPress();assert(!pending);sfxPlay(SFX_EAT);drain();assert(sound());
 reset();gOn=false;audioTrainingPress();drain();assert(sound());
 reset();gScreenAwake=false;audioTrainingPress();sfxPlay(SFX_HATCH);assert(!pending);
 reset();sfxPlay(SFX_EVOLVE);writeHook=muteScreen;drain();assert(samples.size()<=256&&!gAmpOn);
 reset();gMusic=MUS_BATTLE;sfxPlay(SFX_FAINT);writeHook=defeatNow;drain();assert(sound());assert(samples.size()<12000); // interrupted old effect plus 520ms loss
 reset();gMusic=MUS_BATTLE;gActiveEffect=SFX_HIT;assert(effectCanContinue());audioMusic(MUS_NONE);assert(!effectCanContinue());
 reset();gActiveEffect=SFX_EAT;sfxPlay(SFX_HATCH);assert(!effectCanContinue());
 reset();gActiveEffect=SFX_HATCH;sfxPlay(SFX_EAT);assert(effectCanContinue());
 reset();gVol=10;gMusic=MUS_BATTLE;gSyn.note(0,1800,2,15,0,0,100);gSyn.note(1,1700,2,15,0,0,100);pump(100,mixedVolume(gVol,6));for(auto v:samples)assert(abs((int)v)<32767);
 // Verify both channels and all tracks against the original note durations.
 for(int track=0;track<4;track++){const auto &t=MUSIC_TBL[track];uint32_t orig1=0,orig2=0;for(int i=0;i<t.n1;i++)orig1+=t.ch1[i].ms;for(int i=0;i<t.n2;i++)orig2+=t.ch2[i].ms;assert(orig1==orig2);uint8_t r1=5,r2=5;uint32_t scaled1=0,scaled2=0;for(int loop=0;loop<5;loop++){for(int i=0;i<t.n1;i++)scaled1+=musicNoteMs(t.ch1[i].ms,MUS_BATTLE,r1);for(int i=0;i<t.n2;i++)scaled2+=musicNoteMs(t.ch2[i].ms,MUS_BATTLE,r2);assert(scaled1==scaled2&&r1==r2);assert(scaled1==(orig1*(loop+1)*10+5)/11);}uint8_t rem=5;for(int i=0;i<t.n1;i++)assert(musicNoteMs(t.ch1[i].ms,MUS_VICTORY,rem)==t.ch1[i].ms);}
 // Run the real audioTask music scheduler with the I2S mock, not just the math.
 reset();stopOnEmpty=false;musicTarget=138240u*16u;gMusic=MUS_BATTLE;writeHook=stopMusicCapture;drain();assert(samples.size()==musicTarget&&sound());for(auto v:samples)assert(abs((int)v)<32767);dump(dir,"battle110");stopOnEmpty=true;
 reset();sfxPlay(SFX_EAT);writeHook=muteScreen;drain();assert(samples.size()<=256&&!gAmpOn);
 puts("PASS: original v3.112.16 square-wave button/training PCM at all 10 volumes; both partial-write paths, consecutive training and cold-start training");
 puts("PASS: exact PCM after short writes/zero retry, bounded failed writes, rapid consecutive complete taps, battle exit retains pending tap");
 puts("PASS: 110% battle tempo, two-channel cumulative timing over five loops, victory unchanged, exact feeding PCM reversal at all 10 volumes and cancellation");
 puts("PASS: full audio module host compile, every effect audible/non-clipping, mute independence, screen gate, priority interruption, music headroom");
}
''')
 cmd=['g++','-std=c++11','-Wall','-Wextra','-I'+str(p),'-I'+str(r),str(p/'check.cpp'),str(r/'gbsynth.cpp'),'-o',str(p/'check')];subprocess.run(cmd,check=True)
 args=[str(p/'check')]
 if len(sys.argv)==3 and sys.argv[1]=='--pcm':Path(sys.argv[2]).mkdir(parents=True,exist_ok=True);args.append(sys.argv[2])
 subprocess.run(args,check=True)
