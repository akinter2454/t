#!/usr/bin/env python3
"""Compile the production sound driver with deterministic host I2S/RTOS stubs.
Optional --legacy and --latest source roots compare actual references, not hand-composed WAVs.
Without them, compare all captures with the verified reference hash manifest.
"""
import argparse, hashlib, json, subprocess, tempfile
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
MOCKS = {'Arduino.h': '#pragma once\n#include <cstdint>\n#include <cstddef>\n#include <cstring>\n#include <cstdio>\n#include <vector>\n#include <cassert>\nusing QueueHandle_t=void*;using SemaphoreHandle_t=void*;using TaskHandle_t=void*;using BaseType_t=int;\nstatic const int pdTRUE=1,pdPASS=1,OUTPUT=1,LOW=0,HIGH=1;\nstatic uint32_t hostMs; static bool pending; static unsigned char msg[32];static size_t qSize; static bool amp; static bool stopOnEmpty=true;\nstruct Stop{};\ninline uint32_t millis(){return hostMs;}\ninline void delay(uint32_t n){hostMs+=n;}\ninline void pinMode(int,int){} inline void digitalWrite(int,int v){amp=v;}\ninline int pdMS_TO_TICKS(int n){return n;}\ninline void* xQueueCreate(int,size_t s){qSize=s;return (void*)1;}\ninline int xQueuePeek(void*,void* v,int){if(!pending)return 0;memcpy(v,msg,qSize);return 1;}\ninline int xQueueOverwrite(void*,const void* v){memcpy(msg,v,qSize);pending=true;return 1;}\ninline int xQueueSendToFront(void* q,const void* v,int){if(pending)return 0;return xQueueOverwrite(q,v);}\ninline int xQueueSend(void* q,const void* v,int){if(pending)return 0;return xQueueOverwrite(q,v);}\ninline int xQueueReceive(void*,void* v,int n){if(!pending){if(stopOnEmpty)throw Stop{};hostMs+=n;return 0;}memcpy(v,msg,qSize);pending=false;return 1;}\ninline void xQueueReset(void*){pending=false;} inline void vQueueDelete(void*){}\ninline void* xSemaphoreCreateMutex(){return (void*)1;} inline int xSemaphoreTake(void*,int){return 1;} inline void xSemaphoreGive(void*){}\ninline int xTaskCreatePinnedToCore(void(*)(void*),const char*,int,void*,int,void**,int){return 1;}\nstruct SerialType{void println(const char*){} template<class... A>void printf(const char*,A...){} };static SerialType Serial;\n', 'Wire.h': '#pragma once\nstruct WireType{void beginTransmission(int){} void write(int){} int endTransmission(bool=true){return 0;} void requestFrom(int,int){} bool available(){return true;} int read(){return 0;}}; static WireType Wire;\n', 'Preferences.h': '#pragma once\nstruct Preferences{void begin(const char*,bool){} void end(){} bool getBool(const char*,bool x){return x;} unsigned char getUChar(const char*,unsigned char x){return x;} void putBool(const char*,bool){} void putUChar(const char*,unsigned char){} };\n', 'ESP_I2S.h': '#pragma once\n#include "Arduino.h"\nstatic const int I2S_MODE_STD=0,I2S_DATA_BIT_WIDTH_16BIT=0,I2S_SLOT_MODE_STEREO=0,I2S_STD_SLOT_BOTH=0;\nstatic std::vector<int16_t> samples; static void (*writeHook)()=nullptr; static size_t maxWrite=0; static unsigned zeroWrites=0; static unsigned writeCalls=0;\nstruct I2SClass{void setPins(int,int,int,int,int){} bool begin(int,int,int,int,int){return true;} size_t write(uint8_t* p,size_t bytes){++writeCalls;if(zeroWrites){--zeroWrites;return 0;}if(maxWrite&&bytes>maxWrite)bytes=maxWrite;assert(bytes%4==0);for(size_t i=0;i<bytes;i+=4){int16_t a,b;memcpy(&a,p+i,2);memcpy(&b,p+i+2,2);assert(a==b);samples.push_back(a);}hostMs+=bytes/64;if(writeHook)writeHook();return bytes;}};\n'}
HARNESS = '\n#include "audio.cpp"\n#include <algorithm>\n#include <string>\n#include <cstdlib>\n#include <cassert>\nstatic void drain(){try{audioTask(nullptr);}catch(const Stop&){}}\nstatic void reset(){samples.clear();pending=false;gScreenAwake=true;gOn=true;gBtnOn=true;gVol=7;gBtnVol=8;gAmpOn=true;gMusic=MUS_NONE;gSyn.allOff();hostMs=1000;stopOnEmpty=true;writeHook=nullptr;maxWrite=0;zeroWrites=0;writeCalls=0;gUiTapResolving=false;\n#ifndef LEGACY\ngActiveEffect=0xff;gUiActionSound=false;resetMusicMixer(MUS_NONE);gTrainingActive=false;\n#endif\n}\nstatic void dump(const char* dir,const char* name,int vol){char p[512];snprintf(p,sizeof(p),"%s/%s-%02d.pcm",dir,name,vol);FILE* f=fopen(p,"wb");assert(f);fwrite(samples.data(),2,samples.size(),f);fclose(f);}\nstatic bool sound(){return std::any_of(samples.begin(),samples.end(),[](int16_t v){return v!=0;});}\nstatic size_t target=0;\nstatic void stopAtTarget(){if(samples.size()>=target){samples.resize(target);throw Stop{};}}\nstatic void stopScreen(){gScreenAwake=false;writeHook=nullptr;}\nstatic void musicSample(int mode,int vol,size_t count){\n reset();gVol=vol;gMusic=mode;target=count;stopOnEmpty=false;writeHook=stopAtTarget;drain();assert(samples.size()==count&&sound());\n}\nint main(int argc,char**argv){assert(argc==2);audioBegin();assert(gReady&&gQ);\n for(int vol=1;vol<=10;vol++){\n  for(int id=0;id<SFX_COUNT;id++){\n   reset();gVol=gBtnVol=vol;\n#ifndef LEGACY\n   if(battleTransient(id))gMusic=MUS_BATTLE;\n#endif\n   sfxPlay(id);drain();assert(sound());char name[24];snprintf(name,sizeof(name),"sfx%02d",id);dump(argv[1],name,vol);\n  }\n  reset();audioSelfTest();drain();dump(argv[1],"selftest",vol);\n#ifndef LEGACY\n  reset();gBtnVol=vol;audioUiGestureStart();audioTrainingPress();drain();dump(argv[1],"training",vol);\n#endif\n  // Isolated music-only PCM: 8 seconds, repeated at every volume.\n  musicSample(MUS_BATTLE,vol,8*GB_RATE);dump(argv[1],"battle",vol);\n  size_t victoryLen=0;for(uint16_t i=0;i<MUSIC_TBL[3].n1;i++)victoryLen+=MUSIC_TBL[3].ch1[i].ms*16;\n  musicSample(MUS_VICTORY,vol,victoryLen);dump(argv[1],"victorymusic",vol);\n }\n#ifdef RESTORED\n reset();sfxPlay(SFX_TAP);drain();auto button=samples;assert(button.size()==200*16);\n reset();maxWrite=64;zeroWrites=2;sfxPlay(SFX_TAP);drain();assert(samples==button);\n reset();gOn=false;sfxPlay(SFX_TAP);drain();assert(samples==button);\n reset();gBtnOn=false;sfxPlay(SFX_TAP);drain();assert(samples.empty());\n reset();gBtnOn=false;sfxPlay(SFX_PLAY);drain();assert(sound());\n reset();gOn=false;sfxPlay(SFX_PLAY);drain();assert(samples.empty());\n reset();sfxPlay(SFX_MEDAL);writeHook=stopScreen;drain();assert(samples.size()<=256);\n reset();audioUiGestureStart();sfxPlay(SFX_EAT);audioTrainingPress();assert(pending);AudioCue queued;assert(xQueuePeek(gQ,&queued,0)==pdTRUE&&queued.id==SFX_EAT);drain();\n reset();gMusic=MUS_BATTLE;int16_t silent[512]={},out[512],first[512],later[512],effect[512];for(auto &v:effect)v=123;\n mixMusicBlock(silent,first,256);gActiveEffect=SFX_PLAY;uint32_t left=musicLeft[0];uint16_t idx=musicIndex[0];mixMusicBlock(effect,out,256);assert(musicLeft[0]==left&&musicIndex[0]==idx&&std::equal(out,out+512,effect));gActiveEffect=0xff;mixMusicBlock(silent,later,256);\n reset();gMusic=MUS_BATTLE;mixMusicBlock(silent,out,256);assert(std::equal(out,out+512,first));mixMusicBlock(silent,out,256);assert(std::equal(out,out+512,later));\n puts("PASS: PCM partial writes, mute independence, screen gate, semantic click suppression, exclusive unadvanced BGM/resume");\n#endif\n printf("PASS: %d audio IDs, 10 volume levels, button/training, music PCM\\n",SFX_COUNT);\n}\n'
def run(src, mock, out, kind):
    out.mkdir(parents=True,exist_ok=True)
    flags={'legacy':['-DLEGACY'],'latest':[],'restored':['-DRESTORED']}[kind]
    prog=mock/('audio-'+kind)
    subprocess.run(['g++','-std=c++17','-O2',*flags,'-I'+str(mock),'-I'+str(src),str(mock/'check.cpp'),str(src/'gbsynth.cpp'),'-o',str(prog)],check=True)
    subprocess.run([str(prog),str(out)],check=True)
def compare(a,b,name):
    x=a.read_bytes();y=b.read_bytes()
    assert x==y, f'PCM mismatch: {name}: {a.name} ({len(x)} bytes) vs {b.name} ({len(y)} bytes)'
def main():
    ap=argparse.ArgumentParser();ap.add_argument('--legacy',type=Path);ap.add_argument('--latest',type=Path);ap.add_argument('--pcm',type=Path);ap.add_argument('--write-manifest',action='store_true');opt=ap.parse_args()
    with tempfile.TemporaryDirectory() as d:
        tmp=Path(d);m=tmp/'mock';m.mkdir()
        for k,v in MOCKS.items():(m/k).write_text(v)
        (m/'check.cpp').write_text(HARNESS)
        restored=(opt.pcm or tmp/'restored').resolve();run(ROOT,m,restored,'restored')
        count=0
        if opt.legacy:
            old=tmp/'legacy';run(opt.legacy.resolve(),m,old,'legacy')
            for v in range(1,11):
                for i in range(19):
                    if i==1:continue
                    n=f'sfx{i:02}-{v:02}.pcm';compare(restored/n,old/n,'uploaded legacy effect');count+=1
                for name in ('selftest','victorymusic'):
                    n=f'{name}-{v:02}.pcm';compare(restored/n,old/n,'uploaded legacy audio');count+=1
                compare(restored/f'training-{v:02}.pcm',old/f'sfx00-{v:02}.pcm','training = legacy button');count+=1
                for new,legacy in [(19,7),(20,9),(21,7)]:
                    compare(restored/f'sfx{new:02}-{v:02}.pcm',old/f'sfx{legacy:02}-{v:02}.pcm','legacy alias');count+=1
        if opt.latest:
            latest=tmp/'latest';run(opt.latest.resolve(),m,latest,'latest')
            for v in range(1,11):
                for name in ('sfx01','battle'):
                    n=f'{name}-{v:02}.pcm';compare(restored/n,latest/n,'preserved latest exception');count+=1
        manifest={p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(restored.glob('*.pcm'))}
        if opt.write_manifest:
            assert opt.legacy and opt.latest
            (ROOT/'validation/audio_v31138_pcm_sha256.json').write_text(json.dumps(manifest,indent=2)+'\n')
        else:
            expected=json.loads((ROOT/'validation/audio_v31138_pcm_sha256.json').read_text())
            assert manifest==expected,'PCM reference hash mismatch'
        print(f'PASS: {count} byte-for-byte comparison(s) with original source; {len(manifest)} deterministic PCM hashes verified')
if __name__=='__main__':main()
