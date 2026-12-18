#include "save.h"
#include "party.h"
#include <Arduino.h>
#include <Preferences.h>
#include <SD_MMC.h>
#include <string.h>

// Every key the firmware persists. Adding one here is the whole job of adding
// it to the backup; save_test fails if a key exists in NVS and not in this list.
const SaveField SAVE_FIELDS[] = {
  // the creature
  { "init", SK_BOOL },  { "full", SK_U8 },    { "joy", SK_U8 },
  { "ene", SK_U8 },     { "hyg", SK_U8 },     { "poop", SK_U8 },
  { "wgt", SK_U8 },     { "age", SK_U32 },    { "lvmin", SK_U32 },
  { "lvslp", SK_U8 },    { "dexn", SK_I16 },
  { "eggT2", SK_I16 },  { "crack", SK_U8 },   { "mist", SK_U8 },
  { "sleep", SK_BOOL }, { "lend", SK_U8 },    { "seen", SK_U32 },
  { "bond", SK_U8 },    { "nick", SK_STR },   { "froz", SK_BOOL },
  // individual values and training
  { "ivat", SK_U8 },    { "ivdf", SK_U8 },    { "ivsp", SK_U8 },
  { "ivhp", SK_U8 },    { "tatk", SK_U8 },    { "tdef", SK_U8 },
  { "tspe", SK_U8 },    { "thp", SK_U8 },
  // moves
  { "mvs", SK_BYTES },  { "mvlv", SK_U8 },    { "digmv", SK_U8 },
  // flags
  { "bk", SK_BOOL },    { "shy", SK_BOOL },   { "eshy", SK_BOOL },
  { "stpk", SK_BOOL },  { "evop", SK_U8 },    { "slpa", SK_U8 },    { "rtpn", SK_BOOL },
  // the player: outlives every creature, which is exactly why it must be here
  { "tnam", SK_STR },   { "avtr", SK_U8 },    { "badg", SK_U16 },
  { "reg", SK_U8 },     { "egsrc", SK_U8 },   { "r361", SK_BOOL }, { "eggR", SK_BYTES },
  { "badgX", SK_BYTES },{ "badhX", SK_BYTES },
  { "badh", SK_U16 },   { "dexreg", SK_BYTES }, { "dexsh", SK_BYTES },
  { "digreg", SK_BYTES }, { "digshy", SK_BYTES }, { "digbest", SK_BYTES }, { "digmat", SK_BYTES },
  { "strk", SK_U16 },   { "bstrk", SK_U16 },  { "cday", SK_U32 },
  { "hunt", SK_U32 }, { "dggoal", SK_I16 }, { "pkgoal", SK_I16 },
  { "archiveSD", SK_BOOL }, { "archseq", SK_U32 },
  { "medal", SK_U16 },  { "tmedal", SK_U16 }, { "mstone", SK_U16 },
  { "ghi", SK_U16 },    { "shi", SK_U16 },    { "qhi", SK_U16 },
  // v3.17 game extras: missions, earned items/TMs, research and battle tower
  { "xitem", SK_BYTES }, { "xtm", SK_BYTES }, { "xshb", SK_BOOL },
  { "xmd", SK_U32 }, { "xmk", SK_BYTES }, { "xmp", SK_BYTES }, { "xmc", SK_U8 },
  { "xrewards", SK_BYTES }, { "xrew112", SK_BYTES },
  { "xres", SK_BYTES }, { "xobs", SK_I16 },
  { "xtws", SK_U16 }, { "xtwb", SK_U16 },
  { "xevt", SK_U8 }, { "xerk", SK_U8 }, { "xerid", SK_U8 }, { "xerc", SK_U8 }, { "xelast", SK_U32 },
  // v3.23: type exploration, Battle Tower run buffs, three-slot boss progress
  { "xepa", SK_BOOL }, { "xepr", SK_BOOL }, { "xepm", SK_BOOL }, { "xept", SK_U8 },
  { "xepe", SK_U32 }, { "xepn", SK_U32 }, { "xepk", SK_U8 }, { "xepi", SK_U8 }, { "xepc", SK_U8 }, { "xepw", SK_U8 },
  { "xtbf", SK_BYTES }, { "xtbp", SK_BOOL }, { "xtbc", SK_BYTES },
  { "xbwm", SK_U32 }, { "xbwk", SK_U8 }, { "xbwi", SK_U8 }, { "xbwc", SK_U8 },
  // v3.24: treasure-map hunt and persistent rival progression
  { "xmap", SK_U8 }, { "xtrs", SK_U8 }, { "xtrk", SK_U8 }, { "xtri", SK_U8 }, { "xtrc", SK_U8 },
  { "xrvw", SK_U16 }, { "xrvl", SK_U16 }, { "xrve", SK_U32 }, { "xrvm", SK_U32 },
  { "xrvk", SK_U8 }, { "xrvi", SK_U8 }, { "xrvc", SK_U8 }, { "xrvs", SK_U8 }, { "xrvq", SK_U8 }, { "xrvg", SK_U8 }, { "xrvsr", SK_U16 },
  // v3.98.0: five live raising slots. The active pet is still mirrored in the
  // ordinary scalar keys above; these blobs preserve the other tabs.
  { "carev", SK_U8 }, { "carea", SK_U8 },
  // The transaction journal is normally absent. If EXPORT happens during a
  // completed-but-not-yet-cleared switch, preserving it lets CareSlots recover
  // deterministically after IMPORT instead of guessing which tab was current.
  { "caretx", SK_BOOL }, { "carefrom", SK_U8 }, { "careto", SK_U8 },
  { "care0", SK_BYTES }, { "care1", SK_BYTES }, { "care2", SK_BYTES },
  { "care3", SK_BYTES }, { "care4", SK_BYTES },
  // the banked creatures
  { "party", SK_BYTES }, { "box", SK_BYTES }, { "digbmv", SK_U8 }, { "pmflgv", SK_U8 },
  // settings, so a restored device plays the way it did
  { "lang", SK_U8 },    { "snd", SK_BOOL },   { "vol", SK_U8 },
  { "btnsnd", SK_BOOL }, { "btnvol", SK_U8 }, { "btnfix33", SK_BOOL }, { "btnfix37", SK_BOOL },
  { "btnfix38", SK_BOOL }, { "btnfix39", SK_BOOL },
  // Read-only legacy migration keys. Current firmware no longer writes these,
  // but exporting them keeps a just-upgraded old save lossless even before the
  // first normal Pet::save() rewrites the canonical replacements.
  { "gatk", SK_U8 }, { "gdef", SK_U8 }, { "gspe", SK_U8 },
  { "spec", SK_I8 }, { "eggT", SK_I8 },
};
const uint16_t SAVE_FIELD_COUNT = sizeof(SAVE_FIELDS) / sizeof(SAVE_FIELDS[0]);

// Crash-safe A/B mirrors (bankA/bankB and c0a..c4b) are intentionally not
// serialized. `party`/`box` and `care0`..`care4` are the portable canonical
// mirrors; Party::begin() and CareSlots::begin() rebuild fresh CRC/sequence
// records after an IMPORT. This keeps backups independent of journal versions.

#define MAX_VAL 2048       // v3.61 generated research/dex blobs can exceed the old 768-byte box ceiling

static uint16_t crc16(const uint8_t *p, size_t n) {
  uint16_t c = 0xFFFF;
  for (size_t i = 0; i < n; i++) {
    c ^= (uint16_t)p[i] << 8;
    for (int b = 0; b < 8; b++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021)
                                                : (uint16_t)(c << 1);
  }
  return c;
}

static uint8_t widthOf(uint8_t kind) {
  switch (kind) {
    case SK_U8: case SK_I8: case SK_BOOL: return 1;
    case SK_U16: case SK_I16: return 2;
    case SK_U32: return 4;
    default: return 0;               // variable
  }
}

// Reads one field out of NVS. Returns its length, or -1 if the key is absent --
// absent is normal (a fresh save has no party) and is simply left out.
static int readField(Preferences &p, const SaveField &f, uint8_t *val) {
  if (!p.isKey(f.key)) return -1;
  switch (f.kind) {
    case SK_U8:   val[0] = p.getUChar(f.key, 0); return 1;
    case SK_I8:   val[0] = (uint8_t)p.getChar(f.key, 0); return 1;
    case SK_BOOL: val[0] = p.getBool(f.key, false) ? 1 : 0; return 1;
    case SK_U16: { uint16_t v = p.getUShort(f.key, 0); memcpy(val, &v, 2); return 2; }
    case SK_I16: { int16_t v = p.getShort(f.key, 0); memcpy(val, &v, 2); return 2; }
    case SK_U32: { uint32_t v = p.getUInt(f.key, 0); memcpy(val, &v, 4); return 4; }
    case SK_BYTES: {
      size_t n = p.getBytesLength(f.key);
      if (n > MAX_VAL) return -1;
      p.getBytes(f.key, val, n);
      return (int)n;
    }
    case SK_STR: {
      char tmp[64] = {0};
      p.getString(f.key, tmp, sizeof(tmp));
      size_t n = strlen(tmp);
      memcpy(val, tmp, n);
      return (int)n;
    }
  }
  return -1;
}

static void writeField(Preferences &p, const SaveField &f,
                       const uint8_t *val, uint16_t n) {
  switch (f.kind) {
    case SK_U8:   if (n == 1) p.putUChar(f.key, val[0]); break;
    case SK_I8:   if (n == 1) p.putChar(f.key, (int8_t)val[0]); break;
    case SK_BOOL: if (n == 1) p.putBool(f.key, val[0] != 0); break;
    case SK_U16:  if (n == 2) { uint16_t v; memcpy(&v, val, 2); p.putUShort(f.key, v); } break;
    case SK_I16:  if (n == 2) { int16_t v; memcpy(&v, val, 2); p.putShort(f.key, v); } break;
    case SK_U32:  if (n == 4) { uint32_t v; memcpy(&v, val, 4); p.putUInt(f.key, v); } break;
    case SK_BYTES: if (n) p.putBytes(f.key, val, n); break;
    case SK_STR: {
      char tmp[64] = {0};
      if (n >= sizeof(tmp)) return;
      memcpy(tmp, val, n);
      tmp[n] = 0;
      p.putString(f.key, tmp);
      break;
    }
  }
}

size_t saveExportSize() {
  size_t n = SAVE_HDR + 2;
  for (uint16_t i = 0; i < SAVE_FIELD_COUNT; i++)
    n += 1 + strlen(SAVE_FIELDS[i].key) + 1 + 2 + MAX_VAL / 16;
  return n + 1024;                   // the two big blobs
}

size_t saveExport(uint8_t *out, size_t cap) {
  if (cap < SAVE_HDR + 2 || !party.storageWritable()) return 0;
  Preferences p;
  p.begin("tamapoke", true);
  size_t at = SAVE_HDR;
  uint16_t count = 0;
  uint8_t val[MAX_VAL];
  for (uint16_t i = 0; i < SAVE_FIELD_COUNT; i++) {
    const SaveField &f = SAVE_FIELDS[i];
    int n;
    if(!strcmp(f.key,"archseq")) {if(!party.storageReady())continue; uint32_t seq=party.storageSequence();n=4;memcpy(val,&seq,4);}
    else if(!strcmp(f.key,"party")) {static_assert(sizeof(party.slots)<=MAX_VAL,"party backup too large");n=sizeof(party.slots);memcpy(val,party.slots,n);}
    else if(!strcmp(f.key,"box")) {static_assert(sizeof(party.box)<=MAX_VAL,"box backup too large");
      size_t count=LEGACY_BOX_SLOTS;for(size_t j=LEGACY_BOX_SLOTS;j<BOX_SLOTS;++j)if(!party.box[j].empty()){count=BOX_SLOTS;break;}
      n=count*sizeof(PartyMon);memcpy(val,party.box,n);}
    else n = readField(p, f, val);
    if (n < 0) continue;             // absent: nothing to back up
    size_t klen = strlen(f.key);
    if (klen > 15) continue;         // NVS keys cannot be longer anyway
    if (at + 1 + klen + 1 + 2 + (size_t)n + 2 > cap) { p.end(); return 0; }
    out[at++] = (uint8_t)klen;
    memcpy(out + at, f.key, klen); at += klen;
    out[at++] = f.kind;
    out[at++] = (uint8_t)(n & 0xFF);
    out[at++] = (uint8_t)(n >> 8);
    memcpy(out + at, val, (size_t)n); at += (size_t)n;
    count++;
  }
  p.end();
  out[0] = SAVE_MAGIC0; out[1] = SAVE_MAGIC1;
  out[2] = SAVE_MAGIC2; out[3] = SAVE_MAGIC3;
  out[4] = SAVE_VERSION;
  out[5] = (uint8_t)(count & 0xFF);
  out[6] = (uint8_t)(count >> 8);
  out[7] = 0;
  uint16_t c = crc16(out, at);
  out[at++] = (uint8_t)(c & 0xFF);
  out[at++] = (uint8_t)(c >> 8);
  return at;
}

// Looks a key up in the table. An unknown key is skipped rather than trusted:
// the kind on the wire decides nothing, the table does.
static const SaveField *fieldFor(const char *key, uint8_t kind) {
  for (uint16_t i = 0; i < SAVE_FIELD_COUNT; i++)
    if (SAVE_FIELDS[i].kind == kind && !strcmp(SAVE_FIELDS[i].key, key))
      return &SAVE_FIELDS[i];
  return nullptr;
}

bool saveImport(const uint8_t *in, size_t n) {
  if (n < SAVE_HDR + 2) return false;
  if (in[0] != SAVE_MAGIC0 || in[1] != SAVE_MAGIC1 ||
      in[2] != SAVE_MAGIC2 || in[3] != SAVE_MAGIC3) return false;
  if (in[4] < SAVE_MIN_IMPORT_VERSION || in[4] > SAVE_VERSION) return false;
  uint16_t count = (uint16_t)in[5] | ((uint16_t)in[6] << 8);
  uint16_t want = (uint16_t)in[n - 2] | ((uint16_t)in[n - 1] << 8);
  if (crc16(in, n - 2) != want) return false;

  // PASS ONE: walk the whole thing and prove it parses. Nothing is written
  // yet -- a restore that fell over halfway would leave a save that is neither
  // the old one nor the new one, which is the one outcome worse than no backup.
  size_t at = SAVE_HDR;
  uint16_t seen = 0;
  while (at + 4 <= n - 2) {
    uint8_t klen = in[at];
    if (!klen || klen > 15 || at + 1 + klen + 3 > n - 2) return false;
    size_t vat = at + 1 + klen;
    uint8_t kind = in[vat];
    uint16_t vlen = (uint16_t)in[vat + 1] | ((uint16_t)in[vat + 2] << 8);
    if (vlen > MAX_VAL) return false;
    if (vat + 3 + vlen > n - 2) return false;
    uint8_t w = widthOf(kind);
    if (w && vlen != w) return false;          // a scalar of the wrong width
    at = vat + 3 + vlen;
    seen++;
  }
  if (at != n - 2 || seen != count) return false;

  // An older serial-only backup must not overwrite the active SD archive.
  bool importArchive=false; uint32_t importSeq=0; at=SAVE_HDR;
  while(at+4<=n-2){uint8_t k=in[at];size_t v=at+1+k;uint16_t len=in[v+1]|((uint16_t)in[v+2]<<8);if(k==9&&!memcmp(in+at+1,"archiveSD",9)&&len==1&&in[v+3])importArchive=true;if(k==7&&!memcmp(in+at+1,"archseq",7)&&len==4)memcpy(&importSeq,in+v+3,4);at=v+3+len;}
  if(!party.storageWritable())return false;
  if(importArchive&&(!party.storageReady()||!importSeq||importSeq!=party.storageSequence()))return false;
  if(!importArchive&&party.storageReady()){
    if(party.storageCount())return false;
    const char *paths[]={"/tamapoke-bank-a.dat","/tamapoke-bank-b.dat"};
    for(const char *path : paths)
      if(SD_MMC.exists(path)&&!SD_MMC.remove(path))return false;
  }

  // PASS TWO: it parses, so commit. Cleared first, or keys the backup does not
  // contain would survive from whatever save happened to be on the device.
  // v3.46 also clears the critical-progress shadow: an explicit IMPORT must be
  // authoritative, otherwise an older guard could OR badges/training back into
  // the restored snapshot on the next boot.
  Preferences guard;
  if (guard.begin("tamapoke_guard", false)) { guard.clear(); guard.end(); }
  Preferences p;
  p.begin("tamapoke", false);
  p.clear();
  at = SAVE_HDR;
  while (at + 4 <= n - 2) {
    uint8_t klen = in[at];
    char key[16] = {0};
    memcpy(key, in + at + 1, klen);
    size_t vat = at + 1 + klen;
    uint8_t kind = in[vat];
    uint16_t vlen = (uint16_t)in[vat + 1] | ((uint16_t)in[vat + 2] << 8);
    const SaveField *f = fieldFor(key, kind);
    if (f) writeField(p, *f, in + vat + 3, vlen);
    at = vat + 3 + vlen;
  }
  p.end();
  return true;
}
