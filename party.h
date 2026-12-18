#pragma once
#include <Arduino.h>
#include <Preferences.h>

// The party: pets that finished their life and were kept, rather than being
// dissolved into a single Pokedex bit like every previous ending did.
//
// Only the two endings the player CHOOSES bank a pet -- farewell and release.
// A runaway does not: it is the game's one punishing outcome, and letting a
// neglected pet come back as a team member would take the sting out of it.
#define PARTY_SLOTS 6
// The box: storage beyond the six that fight. Deliberately a SEPARATE NVS key
// rather than a bigger party blob -- growing that blob would change its stride
// and the length-based migration in begin() cannot tell a stride change from a
// slot-count change, so an existing party would be read back misaligned. A new
// key is purely additive and cannot corrupt anything.
#define LEGACY_BOX_SLOTS 18
#define BOX_SLOTS 48
#define STORAGE_SLOTS 2048
#define STORAGE_EXTRA (STORAGE_SLOTS - PARTY_SLOTS - BOX_SLOTS)
#define MOVE_SLOTS 4    // the same four every trainer gets in the real games
enum : uint8_t { PMON_LOCKED = 0x01, PMON_FAVORITE = 0x02 };

// A retired pet. Its level is frozen at the moment it joined; it does not keep
// ageing, and nothing about it can be trained any further.
struct PartyMon {
  int16_t dex = 0;      // Pokedex number, 0 = empty slot
  uint16_t level = 1;   // frozen at the moment it was banked
  uint16_t medals = 0;  // what it earned in life
  uint8_t ivAtk = 0, ivDef = 0, ivSpe = 0, ivHp = 0;
  uint8_t trAtk = 0, trDef = 0, trSpe = 0;
  uint8_t shiny = 0;
  char nick[12] = "";
  // Frozen with everything else: the moves you chose while it was alive are
  // what it fights with forever. 0 = empty slot (MOVE_TBL[0] is the "-" filler).
  // Appended at the END of the struct on purpose -- Party::begin() migrates
  // older, shorter blobs by length, and that only works if nothing moved.
  uint8_t moves[MOVE_SLOTS] = { 0, 0, 0, 0 };
  uint8_t trHp = 0;  // append-only for backward-compatible bank migration
  // v3.106.0 append-only protection bit. Keeping it inside the record means a
  // locked creature stays locked when party/box slots are swapped. Older raw
  // records load with this byte zero through the existing stride migration.
  uint8_t flags = 0;

  bool empty() const { return dex < 1; }
  bool locked() const { return (flags & PMON_LOCKED) != 0; }
  bool favorite() const { return (flags & PMON_FAVORITE) != 0; }
};

class Party {
public:
  PartyMon slots[PARTY_SLOTS];
  PartyMon box[BOX_SLOTS];

  void begin();
  bool beginStorage(bool sdMounted);
  bool storageReady() const { return _archive != nullptr && !_storageBlocked; }
  bool storageWritable() const { return !_storageBlocked; }
  uint16_t storageCapacity() const { return storageReady() ? STORAGE_SLOTS : PARTY_SLOTS + BOX_SLOTS; }
  uint16_t storageCount() const;
  PartyMon &storageAt(uint16_t i);
  const PartyMon &storageAt(uint16_t i) const;
  bool storageAdd(const PartyMon &m);
  bool storageRelease(uint16_t i);
  bool storageSwapTeam(uint8_t team, uint16_t index);
  bool storageToggleFavorite(uint16_t index);
  uint32_t storageSequence() const { return _archiveSeq; }                 // load from NVS
  uint8_t count() const;
  bool isFull() const { return count() >= PARTY_SLOTS; }
  int firstFree() const;        // index of the first empty slot, -1 if full
  bool add(const PartyMon &m);  // into the first free slot; false if full
  bool replaceAt(uint8_t i, const PartyMon &m);
  bool releaseAt(uint8_t i);    // free a slot again
  bool save();
  uint8_t boxCount() const;
  int boxFirstFree() const;
  bool boxAdd(const PartyMon &m);     // into the first free box slot
  bool boxReleaseAt(uint8_t i);
  void boxSave();
  // Swaps a party slot with a box slot. Either may be empty, so this doubles as
  // deposit and withdraw rather than needing three separate operations.
  bool swapPartyBox(uint8_t partyIdx, uint8_t boxIdx);

  // combat stats of a party member, same formula as the live pet's
  uint16_t atkOf(const PartyMon &m) const;
  uint16_t defOf(const PartyMon &m) const;
  uint16_t speOf(const PartyMon &m) const;
  uint16_t vitOf(const PartyMon &m) const;
  uint16_t spaOf(const PartyMon &m) const;
  uint16_t spdOf(const PartyMon &m) const;

private:
  Preferences prefs;
  PartyMon *_archive = nullptr;
  uint32_t _archiveSeq = 0;
  bool _storageBlocked = false;
  bool saveStorage();
};

extern Party party;
