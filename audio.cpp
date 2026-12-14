#include "audio.h"
#include "gbsynth.h"
#include "music.h"
#include "pin_config.h"
#include <Arduino.h>
#include <Wire.h>
#include <ESP_I2S.h>
#include <Preferences.h>

// ---------------------------------------------------------------------------
// Audio del TamaPoke: códec ES8311 (DAC -> amplificador PA -> altavoz) por I2S.
// Init del ES8311 portado del driver oficial de Espressif (esp-bsp), fijado a
// MCLK=4.096MHz (256*fs), 16kHz, 16-bit, esclavo I2S. Los efectos son tonos
// cuadrados (estilo Game Boy) sintetizados en una tarea aparte para no
// bloquear el loop de juego.
// ---------------------------------------------------------------------------

#define ES8311_ADDR 0x18
#define SAMPLE_RATE 16000

static I2SClass i2s;
static bool gReady = false;
static volatile bool gOn = true;
static volatile bool gBtnOn = true;
static QueueHandle_t gQ = nullptr;
static SemaphoreHandle_t gAudioMutex = nullptr;
static TaskHandle_t gAudioTaskHandle = nullptr;
static volatile bool gAmpOn = false;
static volatile bool gTrainingActive = false;
static volatile bool gScreenAwake = true;  // transient power-state mute; never persisted
static volatile uint32_t gAmpHoldUntil = 0;
static const uint8_t AUDIO_SELFTEST_ID = 0xFE;
static const uint8_t AUDIO_TRAIN_TAP_ID = 0xFD;

// ---- I2C del códec ----
static bool esW(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(ES8311_ADDR);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}
static uint8_t esR(uint8_t reg) {
  Wire.beginTransmission(ES8311_ADDR);
  Wire.write(reg);
  Wire.endTransmission(false);
  Wire.requestFrom(ES8311_ADDR, 1);
  return Wire.available() ? Wire.read() : 0;
}

// Secuencia de init VERIFICADA EN ESTA PLACA (proyecto PlaneRadar2.0, misma
// Waveshare 1.75). Clave: reloj DERIVADO DEL BCLK (reg01=0xBF, sin MCLK externo)
// y referencia interna que alimenta el DAC (reg44=0x58); sin esos dos el codec
// respondia por I2C pero no salia audio. 16kHz, 16-bit, esclavo I2S.
static bool es8311Init() {
  Wire.beginTransmission(ES8311_ADDR);
  if (Wire.endTransmission() != 0) return false;

  // open()
  esW(0x0D, 0xFA); esW(0x44, 0x08); esW(0x44, 0x08);  // power up + quirk de 1a escritura
  esW(0x01, 0x30); esW(0x02, 0x00); esW(0x03, 0x10); esW(0x16, 0x24);
  esW(0x04, 0x10); esW(0x05, 0x00); esW(0x0B, 0x00); esW(0x0C, 0x00);
  esW(0x10, 0x1F); esW(0x11, 0x7F);
  esW(0x00, 0x80); esW(0x00, 0x80);                   // reset clock, esclavo
  esW(0x01, 0xBF);                                    // clk src = BCLK (sin MCLK externo)
  { uint8_t r = esR(0x06); r &= ~0x20; esW(0x06, r); }  // SCLK no invertido
  esW(0x13, 0x10); esW(0x1B, 0x0A); esW(0x1C, 0x6A);
  esW(0x44, 0x58);                                    // referencia interna -> alimenta el DAC

  // config_sample(): BCLK*8 = DIG_MCLK
  esW(0x02, 0x18); esW(0x05, 0x00); esW(0x03, 0x10); esW(0x04, 0x20);
  { uint8_t r = esR(0x07); r &= 0xC0; esW(0x07, r); }
  esW(0x08, 0xFF);
  { uint8_t r = esR(0x06); r &= 0xE0; r |= 0x03; esW(0x06, r); }  // bclk_div=4

  // formato I2S 16-bit
  esW(0x09, 0x0C); esW(0x0A, 0x0C);

  // start() DAC esclavo
  esW(0x00, 0x80); esW(0x01, 0xBF); esW(0x09, 0x0C); esW(0x0A, 0x0C);
  esW(0x17, 0xBF); esW(0x0E, 0x02); esW(0x12, 0x00); esW(0x14, 0x1A);
  esW(0x0D, 0x01); esW(0x15, 0x40); esW(0x37, 0x08); esW(0x45, 0x00);

  // volumen + unmute
  esW(0x32, 0xBF);                                    // volumen DAC ~0 dB
  { uint8_t r = esR(0x31); r &= 0x9F; esW(0x31, r); }  // unmute
  return true;
}

// ---- sintetizador de tono cuadrado ----
struct Note { uint16_t f, ms; };

static const Note N_TAP[]    = {{784, 58}, {0, 10}, {1047, 72}};  // v3.34: repeatable virtual-pet chirp on the original synth path
// Feeding reuses the play sound, but its audible PCM is reversed.
static constexpr Note N_PLAY[]   = {{784, 45}, {988, 60}};
static const Note N_HEART[]  = {{1047, 55}, {1319, 90}};
static const Note N_HATCH[]  = {{523, 80}, {659, 80}, {784, 110}, {1047, 170}};
static const Note N_EVOLVE[] = {{523, 80}, {659, 80}, {784, 80}, {1047, 90}, {1319, 230}};
static const Note N_MEDAL[]  = {{784, 70}, {0, 25}, {784, 70}, {0, 25}, {1047, 200}};
static const Note N_DENY[]   = {{440, 65}, {0, 45}, {330, 105}};
static const Note N_BYE[]    = {{784, 150}, {659, 150}, {523, 280}};
static const Note N_LEVEL[]  = {{784, 70}, {1047, 130}};

struct SfxDef { const Note *n; uint8_t len; uint8_t mix; };
// mix is a 0..10 relative loudness applied on top of the user's game volume.
// Short transients (hit/deny/status) are intentionally quieter than milestone
// cues so the small speaker stays clear instead of every event hitting equally.
// battle cues, deliberately short: they land between turns, not over them
static const Note N_HIT[]    = { {180, 40}, {120, 50} };
static const Note N_BEAM[]   = { {880, 30}, {1180, 30}, {1560, 60} };
static const Note N_STATUS[] = { {440, 60}, {370, 60}, {330, 90} };
static const Note N_SUPER[]  = { {1200, 40}, {1600, 40}, {2000, 80} };
static const Note N_FAINT[]  = { {520, 90}, {400, 110}, {300, 140}, {200, 200} };
static const Note N_VICTORY[] = { {784, 120}, {784, 120}, {784, 120}, {1047, 320},
                                  {880, 140}, {1047, 420} };
static const Note N_CRIT[]     = { {1568, 35}, {1976, 45}, {2637, 95} };
static const Note N_DISCOVER[] = { {659, 65}, {784, 65}, {1047, 90}, {1319, 180} };
static const Note N_DEFEAT[] = {{440, 100}, {0, 80}, {330, 200}, {262, 140}};
static const Note N_TRAIN_DONE[] = {{784, 55}, {1047, 95}};
static const Note N_TRAIN_MISS[] = {{392, 75}, {0, 75}, {294, 150}};
static const Note N_JOGRESS[]  = { {330, 70}, {494, 70}, {659, 80}, {988, 100}, {1319, 240} };

static const SfxDef SFX[SFX_COUNT] = {
  {N_TAP, 3, 10}, {N_PLAY, 2, 7}, {N_PLAY, 2, 7}, {N_HEART, 2, 7}, {N_HATCH, 4, 9},
  {N_EVOLVE, 5, 9}, {N_MEDAL, 5, 8}, {N_DENY, 3, 6}, {N_BYE, 3, 7}, {N_LEVEL, 2, 7},
  {N_HIT, 2, 6}, {N_BEAM, 3, 7}, {N_STATUS, 3, 6}, {N_SUPER, 3, 8}, {N_FAINT, 4, 7},
  {N_VICTORY, 6, 9}, {N_CRIT, 3, 8}, {N_DISCOVER, 4, 8}, {N_JOGRESS, 5, 9},
  {N_DEFEAT, 4, 8}, {N_TRAIN_DONE, 2, 8}, {N_TRAIN_MISS, 3, 7},
};

// A loop, not a one-shot: the task walks it and starts over.
static const Note M_BATTLE[] = {
  {392, 150}, {523, 150}, {659, 150}, {523, 150},
  {440, 150}, {587, 150}, {698, 150}, {587, 150},
  {392, 150}, {523, 150}, {659, 200}, {0, 100},
  {659, 120}, {587, 120}, {523, 120}, {440, 240}, {0, 160},
};
static const Note M_VICTORY[] = {
  {784, 140}, {880, 140}, {988, 140}, {1047, 420}, {0, 200},
};
struct TuneDef { const Note *n; uint8_t len; bool loop; };
static const TuneDef MUSIC[] = {
  { nullptr, 0, false },
  { M_BATTLE, 17, true },
  { M_VICTORY, 5, false },
};
static volatile uint8_t gMusic = MUS_NONE;
static volatile uint8_t gVol = 7;
static volatile uint8_t gBtnVol = 8;
static volatile bool gUiTapResolving = false;
static bool gUiActionSound = false; // owned by input/loop task
struct AudioCue { uint8_t id; uint32_t at; };
static volatile uint8_t gActiveEffect = 0xFF;
static bool cueFresh(const AudioCue &cue, uint32_t now) {
  const bool milestone = cue.id==SFX_HATCH || cue.id==SFX_EVOLVE || cue.id==SFX_JOGRESS || cue.id==SFX_VICTORY || cue.id==SFX_DEFEAT || cue.id==SFX_BYE;
  return cue.id==AUDIO_SELFTEST_ID || now-cue.at<=(cue.id==AUDIO_TRAIN_TAP_ID ? 180u : milestone ? 1200u : 350u);
}
static uint8_t cuePriority(uint8_t id){
  if(id==AUDIO_SELFTEST_ID)return 3;
  if(id==SFX_HATCH||id==SFX_EVOLVE||id==SFX_JOGRESS||id==SFX_VICTORY||id==SFX_DEFEAT||id==SFX_BYE)return 2;
  return (id==SFX_TAP || id==AUDIO_TRAIN_TAP_ID)?0:1;
}
// A single pending cue: no backlog of stale clicks or notifications.
static void queueCue(uint8_t id) {
  if (!gQ) return;
  AudioCue cue = {id, millis()};
  if (id == AUDIO_TRAIN_TAP_ID) {
    // A fast training click may have one pending successor, but never a
    // backlog or priority over the training-completion/other semantic cue.
    AudioCue queued;
    if (gActiveEffect != 0xFF && cuePriority(gActiveEffect) > 0) return;
    if (xQueuePeek(gQ,&queued,0)==pdTRUE && cueFresh(queued,cue.at) && cuePriority(queued.id)>0) return;
    xQueueOverwrite(gQ, &cue);
  } else if (id == SFX_TAP) {
    if (gActiveEffect != 0xFF && cuePriority(gActiveEffect) > 0) return;
    // Keep one latest successor even while a button chirp is playing.
    // Never overwrite a fresh semantic cue or accumulate stale taps.
    AudioCue queued;
    if (xQueuePeek(gQ,&queued,0)==pdTRUE && cueFresh(queued,cue.at) && cuePriority(queued.id)>0) return;
    xQueueOverwrite(gQ, &cue);
  } else {
    if (id == gActiveEffect && id != AUDIO_SELFTEST_ID) return;
    AudioCue queued;
    if(xQueuePeek(gQ,&queued,0)==pdTRUE && cueFresh(queued,cue.at)){
      if(queued.id==id || cuePriority(queued.id)>cuePriority(id))return;
    }
    xQueueOverwrite(gQ, &cue);
  }
}

static int16_t buf[256 * 2];  // estéreo intercalado (L=R)
static int16_t mono[256];
static GbSynth gSyn;

static uint8_t mixedVolume(uint8_t base, uint8_t mix) {
  if (!base || !mix) return 0;
  uint8_t v = (uint8_t)(((uint16_t)base * mix + 5U) / 10U);
  return v ? v : 1;
}

// The SFX tables are written in Hz; the synth speaks the Game Boy's frequency
// register. Converting here means the cues did not have to be rewritten.
static uint16_t hzToGb(uint16_t hz) {
  if (!hz) return 0;
  int32_t f = 2048 - (int32_t)(131072u / hz);
  return (f < 0 || f > 2047) ? 0 : (uint16_t)f;
}

// A successful I2S write need not consume the entire block. Keep the
// unwritten suffix until accepted; bound no-progress retries so a failed
// device cannot hang the worker. PCM is interleaved stereo.
static bool writePcmBlock(const int16_t *data, size_t frames) {
  uint8_t *bytes = (uint8_t *)data;
  const size_t total = frames * 4;
  size_t sent = 0;
  uint8_t stalls = 0;
  while (sent < total && gScreenAwake) {
    size_t n = i2s.write(bytes + sent, total - sent);
    if (n > total - sent) return false;
    if (!n) { if (++stalls >= 3) return false; delay(1); continue; }
    sent += n;
    stalls = 0;
  }
  return sent == total;
}

// Raw square-wave output is kept only for the settings self-test. Normal UI
// feedback uses the original GbSynth effect path again in v3.34 because that
// path is already proven to retrigger reliably on this hardware.
static void playRawSquare(uint16_t f, uint16_t ms, uint8_t volume) {
  int total = SAMPLE_RATE * ms / 1000;
  if (total <= 0) return;
  const uint32_t step = (uint32_t)(((uint64_t)f << 32) / SAMPLE_RATE);
  const int16_t amp = (int16_t)(850 * (volume > 10 ? 10 : volume));  // max 8500
  uint32_t phase = 0;
  int done = 0;
  while (done < total) {
    if (!gScreenAwake || ((gActiveEffect==SFX_TAP || gActiveEffect==AUDIO_TRAIN_TAP_ID) && (!gBtnOn || !gBtnVol))) break;
    int n = total - done; if (n > 256) n = 256;
    for (int i = 0; i < n; i++) {
      int16_t v = 0;
      if (f && volume) {
        v = (phase & 0x80000000u) ? -amp : amp;
        int idx = done + i;
        // Short ramps avoid a loud click when PA wakes up.
        if (idx < 24) v = (int16_t)(v * idx / 24);
        else if (idx > total - 40) v = (int16_t)(v * ((total - idx) > 0 ? (total - idx) : 0) / 40);
        phase += step;
      }
      buf[i * 2] = v;
      buf[i * 2 + 1] = v;
    }
    if (!writePcmBlock(buf, n)) break;
    done += n;
  }
}

static void playUiChirpDirect(uint8_t volume) {
  // v3.38: use frequencies/durations close to the known-good speaker self-test.
  // The previous 52/60 ms chirp could finish while the tiny PA was still waking.
  playRawSquare(720, 42, volume);
  playRawSquare(0, 8, volume);
  playRawSquare(1020, 52, volume);
  playRawSquare(0, 8, volume);
}

static void playAudioSelfTest() {
  // Forced diagnostic tone: ignores mute settings so the user can distinguish
  // an audio-path problem from a preference/volume problem.
  playRawSquare(659, 110, 8);
  playRawSquare(0, 35, 8);
  playRawSquare(880, 110, 8);
  playRawSquare(0, 35, 8);
  playRawSquare(1175, 160, 8);
}

// Renders `ms` of GbSynth game/music audio and pushes it to the codec. UI
// feedback and the explicit settings self-test use the direct raw I2S helper.
static bool battleTransient(uint8_t id) {
  return id==SFX_HIT || id==SFX_BEAM || id==SFX_STATUS || id==SFX_SUPER || id==SFX_FAINT || id==SFX_CRIT;
}
static bool effectCanContinue() {
  if (!gScreenAwake) return false;
  const uint8_t id=gActiveEffect;
  if (id==AUDIO_SELFTEST_ID) return true;
  if (id==SFX_TAP || id==AUDIO_TRAIN_TAP_ID) return gBtnOn && gBtnVol;
  if (!gOn || !gVol) return false;
  if (id==0xFF) return gMusic!=MUS_NONE;
  if (battleTransient(id) && gMusic==MUS_NONE) return false;
  AudioCue pending;
  if (gQ && xQueuePeek(gQ,&pending,0)==pdTRUE && cueFresh(pending,millis()) && cuePriority(pending.id)>cuePriority(id)) return false;
  return true;
}

static void pump(uint32_t ms, uint8_t volume) {
  uint32_t left = (uint32_t)((uint64_t)ms * GB_RATE / 1000);
  while (left) {
    if (!gScreenAwake || (volume && !effectCanContinue())) break;
    size_t n = left > 256 ? 256 : left;
    gSyn.render(mono, n, volume);
    for (size_t i = 0; i < n; i++) { buf[i * 2] = mono[i]; buf[i * 2 + 1] = mono[i]; }
    if (!writePcmBlock(buf, n)) break;
    left -= n;
  }
}

// Reverse the actual play PCM, not just the note order. Keep the common
// 24 ms silent tail outside the reversal, and use the same volume and synth.
// Static scratch avoids allocating memory or growing the audio task stack.
static constexpr size_t EAT_PCM_SAMPLES = (N_PLAY[0].ms + N_PLAY[1].ms) * GB_RATE / 1000;
static_assert(sizeof(N_PLAY)/sizeof(N_PLAY[0]) == 2, "Update feeding PCM size if play notes change");
static int16_t eatPcm[EAT_PCM_SAMPLES];
static void playEatReversed(uint8_t volume) {
  size_t used = 0;
  const SfxDef &d = SFX[SFX_PLAY];
  gSyn.allOff();
  for (uint8_t i = 0; i < d.len; ++i) {
    if (!effectCanContinue()) return;
    const uint16_t f = hzToGb(d.n[i].f);
    const size_t count = (uint32_t)d.n[i].ms * GB_RATE / 1000;
    if (count > EAT_PCM_SAMPLES - used) return;
    if (f) gSyn.note(0, f, 1, 14, -1, 4, d.n[i].ms);
    else gSyn.silence(0);
    gSyn.render(eatPcm + used, count, volume);
    used += count;
  }
  while (used && effectCanContinue()) {
    const size_t n = used > 256 ? 256 : used;
    for (size_t i = 0; i < n; ++i) {
      const int16_t v = eatPcm[--used];
      buf[i * 2] = v;
      buf[i * 2 + 1] = v;
    }
    if (!writePcmBlock(buf, n)) break;
  }
}

// 110% battle tempo. Carry fractional milliseconds separately per channel
// so two equal-duration tracks stay aligned even with different note counts.
static uint32_t musicNoteMs(uint16_t ms, uint8_t music, uint8_t &remainder) {
  if (music != MUS_BATTLE) return ms;
  const uint32_t scaled=(uint32_t)ms*10u+remainder;
  remainder=(uint8_t)(scaled%11u);
  return scaled/11u;
}

static bool audioLock(uint32_t waitMs = 250) {
  return gAudioMutex && xSemaphoreTake(gAudioMutex, pdMS_TO_TICKS(waitMs)) == pdTRUE;
}
static void audioUnlock() {
  if (gAudioMutex) xSemaphoreGive(gAudioMutex);
}

static void audioTask(void *) {
  AudioCue cue;
  // where each music channel has got to, and when its current note ends
  uint16_t mi1 = 0, mi2 = 0;
  uint32_t at1 = 0, at2 = 0, clock = 0;
  uint8_t playing = MUS_NONE;
  uint8_t rem1=5, rem2=5; // nearest-ms cumulative rounding

  for (;;) {
    // Game audio and the little handheld button beep are independent. Turning
    // off game sound must not silence button feedback, and turning button
    // sound off must not mute battle/music effects. If game sound is muted,
    // stop any melody envelope that was already active; a button beep can then
    // start cleanly from the queue below.
    if (!gReady || !gOn || !gScreenAwake) gSyn.allOff();
    uint8_t m = (gOn && gReady && gScreenAwake && gVol) ? gMusic : MUS_NONE;
    if (gReady && gScreenAwake && gTrainingActive && ((gBtnOn && gBtnVol) || (gOn && gVol)) && !gAmpOn && audioLock(20)) {
      digitalWrite(PA, HIGH);
      delay(85);
      gAmpOn = true;
      playRawSquare(0, 20, 0);
      gAmpHoldUntil = millis() + 1200;
      audioUnlock();
    }
    bool wantAudio = (m != MUS_NONE) || gSyn.busy();
    if (!gReady) { m = MUS_NONE; wantAudio = false; }

    // An effect always wins the melody voice. SFX_TAP is mixed at the separate
    // button volume; every other cue follows the game-sound setting/volume.
    if (xQueueReceive(gQ, &cue, wantAudio ? 0 : pdMS_TO_TICKS(40)) == pdTRUE) {
      uint8_t id=cue.id;
      // Never play an old queued touch/action long after the event.
      if (!gScreenAwake || !cueFresh(cue,millis())) continue;
      // Settings self-test is deliberately forced even when sound toggles are
      // off. It verifies I2S -> ES8311 -> PA -> speaker as one path.
      if (id == AUDIO_SELFTEST_ID) {
        if (gReady && audioLock(500)) {
          if (!gAmpOn) {
            digitalWrite(PA, HIGH);
            delay(85);
            gAmpOn = true;
            playRawSquare(0, 20, 8);
          }
          gActiveEffect=id;
          gSyn.allOff();
          playAudioSelfTest();
          gSyn.allOff();
          at1=at2=clock;
          gActiveEffect=0xFF;
          gAmpHoldUntil = millis() + 900;
          audioUnlock();
        }
        continue;
      }

      bool isTrainingTap = (id == AUDIO_TRAIN_TAP_ID);
      bool isButton = (id == SFX_TAP) || isTrainingTap;
      bool allowed = gReady && gScreenAwake && (isButton || id < SFX_COUNT) && (isButton ? gBtnOn : gOn);
      uint8_t effectVol = isButton ? gBtnVol : (id < SFX_COUNT ? mixedVolume(gVol, SFX[id].mix) : 0);
      if (allowed && effectVol && audioLock(500)) {
        gActiveEffect=id;
        // Stop BOTH music channels and the noise voice before every effect.
        gSyn.allOff();
        if (!gAmpOn) {
          digitalWrite(PA, HIGH);
          // The board's PA needs real wake time. MISS was audible because DENY
          // is long, while short GOOD/PERFECT cues could end before the amp was
          // fully awake. Give game SFX a smaller but still safe warm-up too.
          delay(isButton ? 85 : 65);
          gAmpOn = true;
          playRawSquare(0, isButton ? 20 : 18, effectVol);
        }

        if (isButton) {
          gSyn.allOff();
          if (isTrainingTap) playRawSquare(940, 42, effectVol);
          else playUiChirpDirect(effectVol);
          gAmpHoldUntil = millis() + 1200;
        } else {
          if (id == SFX_EAT) {
            playEatReversed(effectVol);
          } else {
            const SfxDef &d = SFX[id];
            for (uint8_t i = 0; i < d.len && effectCanContinue(); i++) {
              uint16_t f = hzToGb(d.n[i].f);
              if (id == SFX_HIT || id == SFX_FAINT)
                gSyn.noise(13, -1, 2, d.n[i].ms, (uint16_t)(4 + i * 4));
              else if (f)
                gSyn.note(0, f, 1, 14, -1, 4, d.n[i].ms);
              else
                gSyn.silence(0);
              pump(d.n[i].ms, effectVol);
            }
          }
          // Keep the PA awake across the defence game's 520 ms feedback flash
          // so the next result tone does not pay the cold-start penalty again.
          gAmpHoldUntil = millis() + 900;
        }
        gSyn.allOff();
        if (gScreenAwake) pump(24, 0); // drain a short silent tail to I2S
        at1=at2=clock; // restart next melody notes, never continue stale envelopes
        gActiveEffect=0xFF;
        if (!gScreenAwake) { digitalWrite(PA, LOW); gAmpOn=false; gAmpHoldUntil=0; }
        audioUnlock();
      }
      continue;
    }

    m = (gOn && gReady && gScreenAwake && gVol) ? gMusic : MUS_NONE;
    if (m == MUS_NONE) {
      // v3.62.9: when a battle/result screen hands control back to a hub, stop
      // any note envelope from the previous music immediately. Previously
      // gMusic changed to NONE but the synth voice could keep sounding until
      // its current note/envelope naturally expired, which made boss BGM appear
      // to leak into the boss menu.
      if (playing != MUS_NONE) gSyn.allOff();
      if (gSyn.busy()) gSyn.allOff();
      // Do not shut the PA down immediately after a UI click. Keeping it warm
      // briefly is what makes rapid consecutive presses audible on this board.
      if (gAmpOn && !gSyn.busy() && (!gScreenAwake || ((!gTrainingActive || ((!gBtnOn || !gBtnVol) && (!gOn || !gVol))) && (int32_t)(millis() - gAmpHoldUntil) >= 0)) && audioLock(20)) {
        if (gAmpOn && !gSyn.busy()) {
          digitalWrite(PA, LOW);
          gAmpOn = false;
        }
        audioUnlock();
      }
      playing = MUS_NONE; mi1 = mi2 = 0; at1 = at2 = clock = 0; rem1=rem2=5;
      continue;
    }

    if (m != playing) { playing = m; mi1 = mi2 = 0; at1 = at2 = clock = 0; rem1=rem2=5; }

    // 0 = the gym leader battle, 3 = the victory fanfare. Winning used to play
    // index 2, which is the WILD BATTLE theme -- so a win sounded like the fight
    // had started again.
    const MusicTrack &t = MUSIC_TBL[(m == MUS_VICTORY) ? 3 : 0];
    // start whichever channel is due
    if (clock >= at1) {
      if (mi1 >= t.n1) {                       // loop, or stop a one-shot
        if (m == MUS_VICTORY) { gMusic = MUS_NONE; continue; }
        mi1 = 0; at1 = clock;
      }
      const MusicNote &n = t.ch1[mi1++];
      const uint32_t duration = musicNoteMs(n.ms,m,rem1);
      if (n.freq) gSyn.note(0, n.freq, n.duty, n.vol, n.envDir, n.envPeriod, duration);
      else gSyn.silence(0);
      at1 = clock + duration;
    }
    if (clock >= at2) {
      if (mi2 >= t.n2) { mi2 = 0; at2 = clock; }
      const MusicNote &n = t.ch2[mi2++];
      const uint32_t duration = musicNoteMs(n.ms,m,rem2);
      if (n.freq) gSyn.note(1, n.freq, n.duty, n.vol, n.envDir, n.envPeriod, duration);
      else gSyn.silence(1);
      at2 = clock + duration;
    }
    uint32_t next = (at1 < at2) ? at1 : at2;
    if (next <= clock) next = clock + 5;
    uint32_t step = next - clock;
    if (step > 60) step = 60;                  // stay responsive to an effect
    if (audioLock(120)) {
      if (!gAmpOn) { digitalWrite(PA, HIGH); delay(85); gAmpOn = true; playRawSquare(0, 20, 0); }
      pump(step, mixedVolume(gVol, 6));
      audioUnlock();
      clock += step;
    } else {
      // A direct UI chirp owns the I2S bus briefly. Do not advance the music
      // clock until audio was actually rendered; this avoids skipped notes.
      delay(1);
    }
  }
}

void audioMusic(uint8_t id) {
  uint8_t next = (id < 3) ? id : MUS_NONE;
  const uint8_t previous=gMusic;
  gMusic=next;
  if (next==MUS_NONE && previous!=MUS_NONE && gQ) {
    AudioCue queued;
    if (xQueuePeek(gQ,&queued,0)==pdTRUE && cuePriority(queued.id)>0) xQueueReset(gQ);
  }
}

void audioSetVolume(uint8_t v) {
  gVol = v > 10 ? 10 : v;
  Preferences p;
  p.begin("tamapoke", false);
  p.putUChar("vol", gVol);
  p.end();
}
uint8_t audioVolume() { return gVol; }

void audioBegin() {
  // I2S primero: arranca el MCLK que necesita el códec para engancharse
  pinMode(PA, OUTPUT);
  digitalWrite(PA, LOW);   // amp apagado; la tarea lo enciende al reproducir

  i2s.setPins(I2S_BCK_IO, I2S_WS_IO, I2S_DO_IO, I2S_DI_IO, I2S_MCK_IO);
  if (!i2s.begin(I2S_MODE_STD, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT,
                 I2S_SLOT_MODE_STEREO, I2S_STD_SLOT_BOTH)) {
    Serial.println("[audio] I2S begin failed");
    return;
  }
  Serial.println("[audio] I2S OK: 16kHz stereo, MCLK=GPIO42, PA=GPIO46");
  if (!es8311Init()) { Serial.println("[audio] ES8311 not responding"); return; }
  Serial.println("[audio] ES8311 OK");

  Preferences p;
  p.begin("tamapoke", true);
  gOn = p.getBool("snd", true);
  gVol = p.getUChar("vol", 7);
  if (gVol > 10) gVol = 7;
  gBtnOn = p.getBool("btnsnd", true);
  gBtnVol = p.getUChar("btnvol", 8);
  if (gBtnVol > 10) gBtnVol = 8;
  bool btnFix33Done = p.getBool("btnfix33", false);
  bool btnFix37Done = p.getBool("btnfix37", false);
  bool btnFix38Done = p.getBool("btnfix38", false);
  bool btnFix39Done = p.getBool("btnfix39", false);
  p.end();

  // Older button-sound builds could persist a silent/zero setting while the
  // actual game audio remained healthy. Repair it ONCE on first v3.33 boot;
  // after that the user's own setting is respected normally.
  if (!btnFix33Done) {
    gBtnOn = true;
    gBtnVol = 8;
    Preferences fix;
    fix.begin("tamapoke", false);
    fix.putBool("btnsnd", true);
    fix.putUChar("btnvol", 8);
    fix.putBool("btnfix33", true);
    fix.end();
  }

  if (!btnFix37Done) {
    // One-time recovery for devices upgraded through the experimental v3.33-
    // v3.36 button-audio builds. The user asked for click feedback on every UI
    // press, so ensure the new direct path is actually enabled once after the
    // update. From then on the normal settings are respected.
    gBtnOn = true;
    gBtnVol = 8;
    Preferences fix;
    fix.begin("tamapoke", false);
    fix.putBool("btnsnd", true);
    fix.putUChar("btnvol", 8);
    fix.putBool("btnfix37", true);
    fix.end();
  }

  if (!btnFix38Done) {
    // v3.38 re-enables button feedback once so an old silent preference cannot
    // hide the PA warm-up fix during the first verification boot.
    gBtnOn = true;
    gBtnVol = 9;
    Preferences fix;
    fix.begin("tamapoke", false);
    fix.putBool("btnsnd", true);
    fix.putUChar("btnvol", 9);
    fix.putBool("btnfix38", true);
    fix.end();
  }


  if (!btnFix39Done) {
    // v3.39 moves normal UI feedback out of the queue and into the touch path.
    // Enable it once so upgrades from any experimental button-audio build can
    // verify the new route immediately. Later boots respect the user's choice.
    gBtnOn = true;
    gBtnVol = 9;
    Preferences fix;
    fix.begin("tamapoke", false);
    fix.putBool("btnsnd", true);
    fix.putUChar("btnvol", 9);
    fix.putBool("btnfix39", true);
    fix.end();
  }

  gReady = true;
  Serial.printf("[audio] ready game=%d vol=%u button=%d btnvol=%u\n",
                gOn ? 1 : 0, gVol, gBtnOn ? 1 : 0, gBtnVol);
  gAudioMutex = xSemaphoreCreateMutex();
  gQ = xQueueCreate(1, sizeof(AudioCue));
  if (!gAudioMutex) Serial.println("[audio] mutex allocation failed; UI beep unavailable");
  if (!gQ) Serial.println("[audio] queue allocation failed; game SFX disabled, direct UI beep still available");
  if (gQ) {
    BaseType_t ok = xTaskCreatePinnedToCore(audioTask, "audio", 5120, nullptr, 1, &gAudioTaskHandle, 0);
    if (ok != pdPASS) {
      Serial.println("[audio] task creation failed; direct UI beep still available");
      vQueueDelete(gQ);
      gQ = nullptr;
    }
  }
  // Boot is silent; only explicit interactions request game effects.
}

void audioUiGestureStart() {
  // Called immediately before the normal UI tap handler. While it is true,
  // old per-screen sfxPlay(SFX_TAP) calls are muted so the common resolver can
  // emit exactly one tactile chirp after the action completes. A boolean is
  // safer than a time debounce: it cannot swallow the first hit of a minigame
  // that starts immediately after a menu tap.
  gUiTapResolving = true;
  gUiActionSound = false;
}

void audioUiPress() {
  // v3.108.0: normal UI feedback is queued AFTER the action has completed.
  // Earlier builds wrote the chirp synchronously here; the action itself was
  // already finished, but the next frame could not render for 130-220 ms while
  // the PA woke and I2S played. A front-of-queue button cue preserves the proven
  // PA/synth route without blocking touch/render responsiveness.
  gUiTapResolving = false;
  // Feeding, petting, hatching, etc. already requested a semantic sound.
  if (gUiActionSound || !gReady || !gScreenAwake || !gBtnOn || !gBtnVol) return;
  if (gQ) { queueCue(SFX_TAP); return; }

  // Rare fallback when the worker task could not be created at boot. Keep the
  // old direct path so button feedback is still available on a degraded boot.
  if (!gAudioMutex || !audioLock(350)) return;
  gSyn.allOff();
  if (!gAmpOn) {
    digitalWrite(PA, HIGH);
    delay(90);
    gAmpOn = true;
    playRawSquare(0, 24, gBtnVol);
  }
  playUiChirpDirect(gBtnVol);
  gAmpHoldUntil = millis() + 1800;
  audioUnlock();
}

void audioSetTrainingActive(bool active) { gTrainingActive = active; }

void audioTrainingPress() {
  if (!gReady || !gScreenAwake || !gQ || !gBtnOn || !gBtnVol) return;
  queueCue(AUDIO_TRAIN_TAP_ID);
}

void sfxPlay(uint8_t id) {
  if (!gReady || !gScreenAwake || !gQ || id >= SFX_COUNT) return;
  bool allowed = (id == SFX_TAP) ? (gBtnOn && gBtnVol) : (gOn && gVol);
  if (!allowed) return;

  if (id == SFX_TAP && gUiTapResolving) return;
  if (id != SFX_TAP && gUiTapResolving && gVol) gUiActionSound = true;
  queueCue(id);
}

bool audioReady() { return gReady; }

bool audioSelfTest() {
  if (!gReady) return false;
  if (!gQ) {
    if (!audioLock(500)) return false;
    if (!gAmpOn) { digitalWrite(PA, HIGH); delay(90); gAmpOn = true; playRawSquare(0, 24, 8); }
    playAudioSelfTest();
    gAmpHoldUntil = millis() + 1200;
    audioUnlock();
    return true;
  }
  AudioCue cue = {AUDIO_SELFTEST_ID,millis()};
  return xQueueOverwrite(gQ, &cue) == pdTRUE;
}

void audioSetButtonEnabled(bool on) {
  gBtnOn = on;
  Preferences p;
  p.begin("tamapoke", false);
  p.putBool("btnsnd", on);
  p.end();
}
bool audioButtonEnabled() { return gBtnOn; }

void audioSetButtonVolume(uint8_t v) {
  gBtnVol = v > 10 ? 10 : v;
  Preferences p;
  p.begin("tamapoke", false);
  p.putUChar("btnvol", gBtnVol);
  p.end();
}
uint8_t audioButtonVolume() { return gBtnVol; }

void audioSetScreenAwake(bool awake) {
  gScreenAwake = awake;
  if (awake) return;
  // Screen-off is an energy state, not a user mute preference. Drop queued
  // notifications/effects and power the PA down immediately; music state is
  // preserved and may resume after the physical-button wake.
  if (gQ) xQueueReset(gQ);
  if (gAudioMutex && audioLock(80)) {
    if (gAmpOn) { digitalWrite(PA, LOW); gAmpOn = false; }
    gAmpHoldUntil = 0;
    audioUnlock();
  }
}
bool audioScreenAwake() { return gScreenAwake; }

void audioSetEnabled(bool on) {
  gOn = on;
  Preferences p;
  p.begin("tamapoke", false);
  p.putBool("snd", on);
  p.end();
}
bool audioEnabled() { return gOn; }
