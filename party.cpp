#include "party.h"
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include "dex.h"
#include "moves.h"
#include "personality.h"
#include "digimon.h"
#include <SD_MMC.h>

Party party;

namespace {
constexpr uint32_t BANK_MAGIC = 0x314B4254UL; // "TBK1"
constexpr uint16_t BANK_VERSION = 2;
constexpr size_t LEGACY_PAYLOAD = sizeof(PartyMon) * (PARTY_SLOTS + LEGACY_BOX_SLOTS);

struct __attribute__((packed)) SafeBankRecord {
  uint32_t magic;
  uint16_t version;
  uint16_t payloadLen;
  uint32_t sequence;
  uint8_t payload[sizeof(PartyMon) * (PARTY_SLOTS + BOX_SLOTS)];
  uint32_t crc;
};

static uint32_t bankCrc(const uint8_t *p, size_t n) {
  uint32_t h = 2166136261UL;
  for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 16777619UL; }
  return h;
}
static bool seqNewer(uint32_t a, uint32_t b) { return (int32_t)(a - b) > 0; }

static void sanitizeMon(PartyMon &m) {
  if (!isCreatureId(m.dex)) { m = PartyMon(); return; }
  if (!isDigimonId(m.dex)) m.dex = canonicalizeRetiredVariant(m.dex);
  if (m.level < 1) m.level = 1;
  if (m.level > 100) m.level = 100;
  if (m.ivAtk > 31) m.ivAtk = 31;
  if (m.ivDef > 31) m.ivDef = 31;
  if (m.ivSpe > 31) m.ivSpe = 31;
  if (m.ivHp > 31) m.ivHp = 31;
  uint8_t hpCap = (uint8_t)(70 + (30 * (uint16_t)m.ivHp) / 31);
  if (m.trHp > hpCap) m.trHp = hpCap;
  m.shiny = !!m.shiny;
  m.flags &= (PMON_LOCKED | PMON_FAVORITE);
  m.nick[sizeof(m.nick)-1] = 0;
  for (uint8_t i=0;i<MOVE_SLOTS;i++) if (m.moves[i] >= MOVE_COUNT) m.moves[i]=0;
  if (isDigimonId(m.dex) && digimonMovesNeedRefresh(m.moves))
    digimonDefaultMoves(digimonIndex(m.dex),(uint8_t)m.level,m.ivAtk,m.ivDef,m.ivSpe,m.ivHp,m.moves);
}

static void clearProtectionFlags(PartyMon *partyMon, PartyMon *boxMon) {
  for (uint8_t i=0;i<PARTY_SLOTS;i++) partyMon[i].flags = 0;
  for (uint8_t i=0;i<BOX_SLOTS;i++) boxMon[i].flags = 0;
}

static bool decodeBank(Preferences &prefs, const char *key,
                       PartyMon *partyOut, PartyMon *boxOut, uint32_t &seqOut) {
  const size_t n = prefs.getBytesLength(key);
  const size_t head = offsetof(SafeBankRecord, payload);
  if (n != sizeof(SafeBankRecord) && n != head + LEGACY_PAYLOAD + sizeof(uint32_t)) return false;
  SafeBankRecord rec{};
  if (prefs.getBytes(key, &rec, n) != n) return false;
  const size_t payload = n - head - sizeof(uint32_t);
  uint32_t stored = 0;
  memcpy(&stored, reinterpret_cast<const uint8_t *>(&rec) + n - sizeof(stored), sizeof(stored));
  if (rec.magic != BANK_MAGIC || rec.payloadLen != payload ||
      !((rec.version == 1 && payload == LEGACY_PAYLOAD) || (rec.version == BANK_VERSION && payload == sizeof(rec.payload))) ||
      stored != bankCrc(reinterpret_cast<const uint8_t *>(&rec), n - sizeof(stored))) return false;
  const size_t po = sizeof(PartyMon) * PARTY_SLOTS;
  for (size_t i = 0; i < BOX_SLOTS; ++i) boxOut[i] = PartyMon();
  memcpy(partyOut, rec.payload, po);
  memcpy(boxOut, rec.payload + po, payload - po);
  for (uint8_t i=0;i<PARTY_SLOTS;i++) sanitizeMon(partyOut[i]);
  for (uint8_t i=0;i<BOX_SLOTS;i++) sanitizeMon(boxOut[i]);
  seqOut = rec.sequence;
  return true;
}

static bool loadLegacyArray(Preferences &prefs, const char *key,
                            PartyMon *dst, size_t slots, bool rollbackFormAware) {
  for (size_t i=0;i<slots;i++) dst[i] = PartyMon();
  size_t stored = prefs.getBytesLength(key);
  if (!stored) return true;
  const size_t curStride = sizeof(PartyMon);
  const size_t curBytes = curStride * slots;

  if (stored == curBytes) {
    if (prefs.getBytes(key, dst, curBytes) != curBytes) return false;
  } else if (stored > curBytes && stored % curStride == 0 && stored % slots != 0) {
    // Same record format with more slots. Keep the first slots records. The
    // exact-slot-count case below has priority when both interpretations are
    // mathematically possible, because that is how v3.58/59 changed stride.
    uint8_t *tmp=(uint8_t*)malloc(stored);
    if(!tmp) return false;
    size_t got=prefs.getBytes(key,tmp,stored);
    if(got==stored) memcpy(dst,tmp,curBytes);
    free(tmp);
    if(got!=stored) return false;
  } else if (stored % slots == 0) {
    size_t stride = stored / slots;
    // Older append-only records, or v3.58/59's append-only form byte. v3.57's
    // PartyMon is 30 bytes on ESP32 and v3.58/59 is 32 due to alignment. Copy
    // each record prefix independently; NEVER memcpy a whole larger blob, which
    // would shift slot 1 onward and invent/duplicate Pokemon.
    bool knownFuture = rollbackFormAware && stride > curStride && stride <= curStride + 4;
    bool knownPast = stride < curStride && stride >= 20;
    if (!knownFuture && !knownPast) return false;
    uint8_t *tmp = (uint8_t *)malloc(stored);
    if (!tmp) return false;
    size_t got = prefs.getBytes(key, tmp, stored);
    if (got == stored) {
      size_t take = stride < curStride ? stride : curStride;
      for (size_t i=0;i<slots;i++) memcpy(&dst[i], tmp + i*stride, take);
    }
    free(tmp);
    if (got != stored) return false;
  } else if (stored > curBytes && stored % curStride == 0) {
    // Same stride, more slots, and an ambiguous divisibility case. This branch
    // is only safe when no known future-stride marker is present.
    if (rollbackFormAware) return false;
    uint8_t *tmp=(uint8_t*)malloc(stored);
    if(!tmp) return false;
    size_t got=prefs.getBytes(key,tmp,stored);
    if(got==stored) memcpy(dst,tmp,curBytes);
    free(tmp);
    if(got!=stored) return false;
  } else {
    return false;
  }
  for (size_t i=0;i<slots;i++) sanitizeMon(dst[i]);
  return true;
}
}

// Same NVS namespace as the pet. v3.57.1 treats party+box as ONE logical bank:
// a party<->box swap must never be half old and half new after a power loss.
void Party::begin() {
  if (_archive) { free(_archive); _archive = nullptr; }
  _archiveSeq=0; _storageBlocked=false;
  for (auto &s : slots) s = PartyMon();
  for (auto &s : box) s = PartyMon();
  prefs.begin("tamapoke", false);
  // PartyMon gained a protection byte in v3.106.0. On ESP32 this byte can
  // occupy what used to be tail padding, so an old safe bank may have the same
  // sizeof(PartyMon) while that byte contains unspecified padding. A one-time
  // schema marker makes the migration deterministic: pre-v3.106 records start
  // unlocked, then subsequent saves preserve the real flag.
  _storageBlocked = prefs.getBool("archiveSD", false);
  const bool migrateProtection = prefs.getUChar("pmflgv", 0) < 1;

  PartyMon pa[PARTY_SLOTS], pb[PARTY_SLOTS];
  static PartyMon ba[BOX_SLOTS], bb[BOX_SLOTS];
  uint32_t sa=0, sb=0;
  bool va=decodeBank(prefs,"bankA",pa,ba,sa);
  bool vb=decodeBank(prefs,"bankB",pb,bb,sb);
  if (va || vb) {
    bool useB = vb && (!va || seqNewer(sb,sa));
    memcpy(slots, useB ? pb : pa, sizeof(slots));
    memcpy(box,   useB ? bb : ba, sizeof(box));
    if (migrateProtection) clearProtectionFlags(slots, box);
    if(prefs.getUChar("digbmv",0)<2){
      for(auto &m:slots)if(isDigimonId(m.dex))digimonDefaultMoves(digimonIndex(m.dex),(uint8_t)m.level,m.ivAtk,m.ivDef,m.ivSpe,m.ivHp,m.moves);
      for(auto &m:box)if(isDigimonId(m.dex))digimonDefaultMoves(digimonIndex(m.dex),(uint8_t)m.level,m.ivAtk,m.ivDef,m.ivSpe,m.ivHp,m.moves);
      save();prefs.putUChar("digbmv",2);
    } else if (migrateProtection) {
      save();
    }
    if (migrateProtection) prefs.putUChar("pmflgv",1);
    return;
  }

  // No safe bank yet: migrate the old raw keys. `form` is a reliable marker
  // that v3.58/59 may have written the larger append-only PartyMon stride.
  bool rollbackFormAware = prefs.isKey("form") || prefs.getUChar("carev",0)==2;
  bool partyOk=loadLegacyArray(prefs,"party",slots,PARTY_SLOTS,rollbackFormAware);
  const size_t rawBoxBytes = prefs.getBytesLength("box");
  const size_t rawBoxSlots = rawBoxBytes && rawBoxBytes != sizeof(box) && rawBoxBytes <= LEGACY_BOX_SLOTS * (sizeof(PartyMon)+4) ? LEGACY_BOX_SLOTS : BOX_SLOTS;
  bool boxOk=loadLegacyArray(prefs,"box",box,rawBoxSlots,rollbackFormAware);
  if (migrateProtection) clearProtectionFlags(slots, box);
  if (!partyOk) {
    Serial.println("SAVE RECOVERY: unreadable legacy party; kept empty rather than misalign records");
    for(auto &s:slots) s=PartyMon();
  }
  if (!boxOk) {
    Serial.println("SAVE RECOVERY: unreadable legacy box; kept empty rather than misalign records");
    for(auto &s:box) s=PartyMon();
  }
  if(prefs.getUChar("digbmv",0)<2){
    for(auto &m:slots)if(isDigimonId(m.dex))digimonDefaultMoves(digimonIndex(m.dex),(uint8_t)m.level,m.ivAtk,m.ivDef,m.ivSpe,m.ivHp,m.moves);
    for(auto &m:box)if(isDigimonId(m.dex))digimonDefaultMoves(digimonIndex(m.dex),(uint8_t)m.level,m.ivAtk,m.ivDef,m.ivSpe,m.ivHp,m.moves);
  }
  if (!_storageBlocked) save(); // seed CRC A/B bank and rewrite legacy v3.57 layout
  prefs.putUChar("digbmv",2);
  if (migrateProtection) prefs.putUChar("pmflgv",1);
}

bool Party::save() {
  if (_storageBlocked) return false;
  if (_archive) return saveStorage();
  uint32_t sa=0,sb=0;
  static PartyMon dummyP[PARTY_SLOTS], dummyB[BOX_SLOTS];
  bool va=decodeBank(prefs,"bankA",dummyP,dummyB,sa);
  bool vb=decodeBank(prefs,"bankB",dummyP,dummyB,sb);
  uint32_t latest = !va ? (vb?sb:0) : !vb ? sa : (seqNewer(sa,sb)?sa:sb);
  uint32_t next=latest+1; if(!next) next=1;

  SafeBankRecord rec{};
  size_t boxN=LEGACY_BOX_SLOTS;
  for(size_t i=LEGACY_BOX_SLOTS;i<BOX_SLOTS;++i) if(!box[i].empty()) {boxN=BOX_SLOTS;break;}
  const size_t boxBytes=boxN*sizeof(PartyMon), po=sizeof(slots);
  const size_t n=offsetof(SafeBankRecord,payload)+po+boxBytes+sizeof(uint32_t);
  rec.magic=BANK_MAGIC; rec.version=boxN==LEGACY_BOX_SLOTS?1:BANK_VERSION;
  rec.payloadLen=po+boxBytes; rec.sequence=next;
  memcpy(rec.payload,slots,po);
  memcpy(rec.payload+po,box,boxBytes);
  uint32_t crc=bankCrc((const uint8_t*)&rec,n-sizeof(crc));
  memcpy(reinterpret_cast<uint8_t*>(&rec)+n-sizeof(crc),&crc,sizeof(crc));
  const char *dst=(next&1u)?"bankB":"bankA";
  bool safeOk=prefs.putBytes(dst,&rec,n)==n;

  if (!safeOk) { Serial.println("SAVE ERROR: expanded bank write failed; old bank retained"); return false; }
  // Legacy mirrors are written only after the atomic logical bank. If a reset
  // interrupts either mirror, next boot still chooses the valid A/B bank.
  bool partyOk=prefs.putBytes("party",slots,sizeof(slots))==sizeof(slots);
  bool boxOk=prefs.putBytes("box",box,boxBytes)==boxBytes;
  if(!safeOk||!partyOk||!boxOk)
    Serial.printf("SAVE ERROR: party bank write failed (safe=%d party=%d box=%d)\n",safeOk,partyOk,boxOk);
  return safeOk;
}

void Party::boxSave() { save(); }

uint8_t Party::boxCount() const {
  uint8_t n=0; for(auto &s:box) if(!s.empty()) n++; return n;
}
int Party::boxFirstFree() const {
  for(int i=0;i<BOX_SLOTS;i++) if(box[i].empty()) return i; return -1;
}
bool Party::boxAdd(const PartyMon &m) {
  int i=boxFirstFree(); if(i<0) return false; box[i]=m; if(save()) return true; box[i]=PartyMon(); return false;
}
bool Party::boxReleaseAt(uint8_t i) {
  if(i>=BOX_SLOTS) return false; PartyMon old=box[i]; box[i]=PartyMon();
  if(save())return true; box[i]=old;return false;
}
bool Party::swapPartyBox(uint8_t partyIdx,uint8_t boxIdx) {
  if(partyIdx>=PARTY_SLOTS||boxIdx>=BOX_SLOTS) return false;
  PartyMon t=slots[partyIdx]; slots[partyIdx]=box[boxIdx]; box[boxIdx]=t;
  if(save())return true;box[boxIdx]=slots[partyIdx];slots[partyIdx]=t;return false;
}
uint8_t Party::count() const {
  uint8_t n=0; for(auto &s:slots) if(!s.empty()) n++; return n;
}
int Party::firstFree() const {
  for(int i=0;i<PARTY_SLOTS;i++) if(slots[i].empty()) return i; return -1;
}
bool Party::add(const PartyMon &m) {
  int i=firstFree(); if(i<0) return false; slots[i]=m; if(save()) return true; slots[i]=PartyMon(); return false;
}
bool Party::replaceAt(uint8_t i,const PartyMon &m) {
  if(i>=PARTY_SLOTS||slots[i].locked())return false;PartyMon old=slots[i];slots[i]=m;
  if(save())return true;slots[i]=old;return false;
}
bool Party::releaseAt(uint8_t i) {
  if(i>=PARTY_SLOTS)return false;PartyMon old=slots[i];slots[i]=PartyMon();
  if(save())return true;slots[i]=old;return false;
}

// Mirrors calcStat() in pet.cpp: base + level + IV contribution + training.
// Kept in step with it by hand; there is no shared home for it that both the
// live pet and a frozen party member could use without dragging Pet in here.
static uint16_t calcStat(uint8_t base, uint8_t iv, uint16_t lvl, uint8_t tr) {
  return (uint16_t)base + lvl + (uint32_t)iv * lvl / 100 + tr;
}

static uint8_t persOf(const PartyMon &m) {
  return personalityIdFor(m.dex, m.ivAtk, m.ivDef, m.ivSpe, m.ivHp);
}
uint16_t Party::atkOf(const PartyMon &m) const {
  return m.empty() ? 0 : personalityApply(calcStat(creatureBaseAtk(m.dex), m.ivAtk, m.level, m.trAtk), persOf(m), PST_ATK);
}
uint16_t Party::defOf(const PartyMon &m) const {
  return m.empty() ? 0 : personalityApply(calcStat(creatureBaseDef(m.dex), m.ivDef, m.level, m.trDef), persOf(m), PST_DEF);
}
uint16_t Party::speOf(const PartyMon &m) const {
  return m.empty() ? 0 : personalityApply(calcStat(creatureBaseSpe(m.dex), m.ivSpe, m.level, m.trSpe), persOf(m), PST_SPE);
}
uint16_t Party::vitOf(const PartyMon &m) const {
  return m.empty() ? 0 : personalityApply(calcStat(creatureBaseHp(m.dex), m.ivHp, m.level, (uint8_t)(10 + m.trHp)), persOf(m), PST_HP);
}
uint16_t Party::spaOf(const PartyMon &m) const {
  return m.empty() ? 0 : personalityApply(calcStat(creatureBaseSpA(m.dex), m.ivAtk, m.level, m.trAtk), persOf(m), PST_SPA);
}
uint16_t Party::spdOf(const PartyMon &m) const {
  return m.empty() ? 0 : personalityApply(calcStat(creatureBaseSpD(m.dex), m.ivDef, m.level, m.trDef), persOf(m), PST_SPD);
}


// A/B SD archive: one logical transaction covers battle team and storage.
// NVS remains a read-only migration source after the first successful commit.
namespace {
struct __attribute__((packed)) ArchiveHeader {
  uint32_t magic, seq;
  uint16_t version, count, stride, reserved;
};
constexpr uint32_t ARCHIVE_MAGIC=0x374B4254UL;
const char *archivePath(bool b){return b?"/tamapoke-bank-b.dat":"/tamapoke-bank-a.dat";}
uint32_t archiveHash(uint32_t h,const void *v,size_t n){const uint8_t*p=(const uint8_t*)v;while(n--){h^=*p++;h*=16777619UL;}return h;}
bool archiveRead(Party &p,bool b,uint32_t &seq,bool apply){
  File f=SD_MMC.open(archivePath(b),FILE_READ);if(!f)return false;
  ArchiveHeader hdr{};bool ok=f.read((uint8_t*)&hdr,sizeof hdr)==sizeof hdr;
  if(!ok||hdr.magic!=ARCHIVE_MAGIC||hdr.version!=1||hdr.stride!=sizeof(PartyMon)||hdr.count!=STORAGE_SLOTS||f.size()!=sizeof hdr+(size_t)hdr.count*sizeof(PartyMon)+4){f.close();return false;}
  uint32_t hash=archiveHash(2166136261UL,&hdr,sizeof hdr);
  PartyMon block[16];
  for(uint16_t pos=0;pos<hdr.count;pos+=16){uint16_t n=min<uint16_t>(16,hdr.count-pos);size_t z=n*sizeof(PartyMon);if(f.read((uint8_t*)block,z)!=z){f.close();return false;}hash=archiveHash(hash,block,z);
    if(apply)for(uint16_t k=0;k<n;k++){sanitizeMon(block[k]);p.storageAt(pos+k)=block[k];}}
  uint32_t expected=0;ok=f.read((uint8_t*)&expected,4)==4&&expected==hash;f.close();if(ok)seq=hdr.seq;return ok;
}
}
PartyMon &Party::storageAt(uint16_t i){
  if(i<PARTY_SLOTS)return slots[i];
  if(i<PARTY_SLOTS+BOX_SLOTS)return box[i-PARTY_SLOTS];
  if(_archive&&i<STORAGE_SLOTS)return _archive[i-PARTY_SLOTS-BOX_SLOTS];
  static PartyMon invalid;return invalid;
}
const PartyMon &Party::storageAt(uint16_t i) const{return const_cast<Party*>(this)->storageAt(i);}
uint16_t Party::storageCount() const{uint16_t n=0;for(uint16_t i=0;i<storageCapacity();++i)if(!storageAt(i).empty())++n;return n;}
bool Party::beginStorage(bool sdMounted){
  if(!sdMounted)return !_storageBlocked;
  if(_archive)return storageReady();
  const bool files=SD_MMC.exists(archivePath(false))||SD_MMC.exists(archivePath(true));
  _archive=(PartyMon*)ps_malloc(sizeof(PartyMon)*STORAGE_EXTRA);
  if(!_archive)_archive=(PartyMon*)malloc(sizeof(PartyMon)*STORAGE_EXTRA);
  if(!_archive){_storageBlocked=files||_storageBlocked;return false;}
  for(uint16_t i=0;i<STORAGE_EXTRA;i++)_archive[i]=PartyMon();
  uint32_t a=0,b=0;bool va=archiveRead(*this,false,a,false),vb=archiveRead(*this,true,b,false);
  if(va||vb){bool useB=vb&&(!va||seqNewer(b,a));uint32_t seq=0;if(!archiveRead(*this,useB,seq,true)){_storageBlocked=true;return false;}_archiveSeq=seq;}
  else if(files||_storageBlocked){_storageBlocked=true;return false;}
  _storageBlocked=false;
  if(!va&&!vb&&!saveStorage()){free(_archive);_archive=nullptr;return false;}
  if(prefs.putBool("archiveSD",true)!=1){_storageBlocked=true;return false;}
  return true;
}
bool Party::saveStorage(){
  if(!_archive||_storageBlocked)return false;
  uint32_t next=_archiveSeq+1;if(!next)next=2;
  ArchiveHeader hdr{ARCHIVE_MAGIC,next,1,STORAGE_SLOTS,sizeof(PartyMon),0};
  bool b=(next&1)!=0;const char*path=archivePath(b);
  File f=SD_MMC.open(path,FILE_WRITE);if(!f)return false;
  uint32_t hash=archiveHash(2166136261UL,&hdr,sizeof hdr);
  bool ok=f.write((const uint8_t*)&hdr,sizeof hdr)==sizeof hdr;
  PartyMon block[16];
  for(uint16_t pos=0;ok&&pos<STORAGE_SLOTS;pos+=16){for(uint16_t k=0;k<16;k++)block[k]=storageAt(pos+k);hash=archiveHash(hash,block,sizeof block);ok=f.write((const uint8_t*)block,sizeof block)==sizeof block;}
  if(ok)ok=f.write((const uint8_t*)&hash,4)==4;f.flush();f.close();
  uint32_t check=0;if(!ok||!archiveRead(*this,b,check,false)||check!=next)return false;
  _archiveSeq=next;return true;
}
bool Party::storageAdd(const PartyMon &m){if(m.empty()||!storageWritable())return false;for(uint16_t i=PARTY_SLOTS;i<storageCapacity();++i)if(storageAt(i).empty()){storageAt(i)=m;if(save())return true;storageAt(i)=PartyMon();return false;}return add(m);}
bool Party::storageRelease(uint16_t i){if(i>=storageCapacity()||storageAt(i).empty()||storageAt(i).locked()||!storageWritable())return false;PartyMon old=storageAt(i);storageAt(i)=PartyMon();if(save())return true;storageAt(i)=old;return false;}
bool Party::storageSwapTeam(uint8_t team,uint16_t index){if(team>=PARTY_SLOTS||index>=storageCapacity()||!storageWritable())return false;if(team==index)return true;PartyMon old=slots[team];slots[team]=storageAt(index);storageAt(index)=old;if(save())return true;storageAt(index)=slots[team];slots[team]=old;return false;}
bool Party::storageToggleFavorite(uint16_t i){if(i>=storageCapacity()||storageAt(i).empty())return false;auto &m=storageAt(i);m.flags^=PMON_FAVORITE;if(save())return true;m.flags^=PMON_FAVORITE;return false;}
