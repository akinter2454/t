#include "game_extras.h"
#include "pet.h"
#include "personality.h"
#include "battle.h"
#include "types.h"
#include <string.h>
#include <stdlib.h>

GameExtras extras;

// Rewards and the progress that earned them share one NVS record. The old
// keys are still written as mirrors for exports and earlier firmware.
struct RewardProgress {
  uint32_t dailyCareDay;
  uint32_t exploreEndEpoch;
  uint32_t exploreEndMinute;
  uint8_t legacyClaimMask;
  uint8_t items[XITEM_EXP]; // exact v3.111.5 prefix
  uint8_t tms[TYPE_COUNT];
  uint8_t exploreActive;
  uint8_t exploreReady;
  uint8_t exploreMatch;
  uint8_t exploreType;
  uint8_t exploreWeather;
  uint8_t exploreRewardKind;
  uint8_t exploreRewardId;
  uint8_t exploreRewardCount;
  uint8_t mapPieces;
  uint8_t treasureState;
  uint8_t treasureRewardKind;
  uint8_t treasureRewardId;
  uint8_t treasureRewardCount;
};

// Separate key keeps the old record's exact layout readable on upgrade.
struct RewardProgress112 {
  RewardProgress base;
  uint32_t eventDay, lastEventMinute;
  uint16_t challengeStage;
  uint8_t xp, eventCount, eventId, eventKind, eventRewardId, eventRewardCount;
};
static_assert(XITEM_EXP == 15, "legacy inventory prefix changed");

// Append-only blobs must survive both catalog growth and a temporary rollback.
// Preferences::getBytes refuses to copy when the stored value is larger than
// the destination buffer, so read the whole old/new value when necessary and
// preserve the common prefix. The tail stays zero-initialised.
static void loadPrefixBlob(Preferences &p, const char *key, void *dst, size_t cap) {
  size_t stored = p.getBytesLength(key);
  if (!stored) return;
  memset(dst, 0, cap);
  if (stored <= cap) {
    p.getBytes(key, dst, cap);
    return;
  }
  uint8_t *tmp = (uint8_t *)malloc(stored);
  if (!tmp) return;
  if (p.getBytes(key, tmp, stored) == stored) memcpy(dst, tmp, cap);
  free(tmp);
}

static uint8_t satAdd8(uint8_t a, uint8_t b, uint8_t cap = 99) {
  uint16_t v = (uint16_t)a + b;
  return v > cap ? cap : (uint8_t)v;
}

static uint8_t rewardTypeFor(const Pet &pet) {
  return isCreatureId(pet.speciesId) ? creatureType1(pet.speciesId) : (uint8_t)random(TYPE_COUNT);
}

void GameExtras::begin() {
  prefs.begin("tamapoke", false);
  RewardProgress112 latest{};
  const bool hasLatest = prefs.getBytesLength("xrew112") == sizeof(latest) &&
                         prefs.getBytes("xrew112", &latest, sizeof(latest)) == sizeof(latest);
  RewardProgress rewards{};
  if (hasLatest) rewards = latest.base;
  const bool hasRewards = hasLatest || (prefs.getBytesLength("xrewards") == sizeof(rewards) &&
                          prefs.getBytes("xrewards", &rewards, sizeof(rewards)) == sizeof(rewards));
  // v3.20 appended one inventory slot. Load older shorter arrays into the
  // front so existing candies and Shiny Charms keep their numeric IDs.
  size_t itemStored = prefs.getBytesLength("xitem");
  bool migrateCompactItems = !hasRewards && itemStored > 0 && itemStored < XITEM_EXP;
  if (hasRewards) {
    memcpy(_items, rewards.items, sizeof(rewards.items));
    _items[XITEM_EXP] = hasLatest ? latest.xp : 0;
    memcpy(_tms, rewards.tms, sizeof(_tms));
    _dailyCareRewardDay = rewards.dailyCareDay;
  } else {
    loadPrefixBlob(prefs, "xitem", _items, sizeof(_items));
    if (prefs.getBytesLength("xtm") == sizeof(_tms)) prefs.getBytes("xtm", _tms, sizeof(_tms));
  }
  _shinyBoost = prefs.getBool("xshb", false);
  _exploreActive = hasRewards ? rewards.exploreActive != 0 : prefs.getBool("xepa", false);
  _exploreReady = hasRewards ? rewards.exploreReady != 0 : prefs.getBool("xepr", false);
  _exploreMatch = hasRewards ? rewards.exploreMatch != 0 : prefs.getBool("xepm", false);
  _exploreType = hasRewards ? rewards.exploreType : prefs.getUChar("xept", T_NORMAL);
  if (_exploreType >= TYPE_COUNT) _exploreType = T_NORMAL;
  _exploreEndEpoch = hasRewards ? rewards.exploreEndEpoch : prefs.getUInt("xepe", 0);
  _exploreEndMinute = hasRewards ? rewards.exploreEndMinute : prefs.getUInt("xepn", 0);
  _exploreRewardKind = hasRewards ? rewards.exploreRewardKind : prefs.getUChar("xepk", REWARD_ITEM);
  _exploreRewardId = hasRewards ? rewards.exploreRewardId : prefs.getUChar("xepi", 0);
  _exploreRewardCount = hasRewards ? rewards.exploreRewardCount : prefs.getUChar("xepc", 0);
  _exploreWeather = hasRewards ? rewards.exploreWeather : prefs.getUChar("xepw", WEATHER_CLEAR);
  if (_exploreWeather >= WEATHER_ACTIVE_COUNT) _exploreWeather = WEATHER_CLEAR;
  _mapPieces = hasRewards ? rewards.mapPieces : prefs.getUChar("xmap", 0);
  if (_mapPieces > 9) _mapPieces = 9;
  _treasureState = hasRewards ? rewards.treasureState : prefs.getUChar("xtrs", 0);
  if (_treasureState > 2) _treasureState = 0;
  _treasureRewardKind = hasRewards ? rewards.treasureRewardKind : prefs.getUChar("xtrk", REWARD_ITEM);
  _treasureRewardId = hasRewards ? rewards.treasureRewardId : prefs.getUChar("xtri", 0);
  _treasureRewardCount = hasRewards ? rewards.treasureRewardCount : prefs.getUChar("xtrc", 0);
  _missionDay = prefs.getUInt("xmd", 0);
  if (prefs.getBytesLength("xmk") == sizeof(_missionKind)) prefs.getBytes("xmk", _missionKind, sizeof(_missionKind));
  if (prefs.getBytesLength("xmp") == sizeof(_missionProg)) prefs.getBytes("xmp", _missionProg, sizeof(_missionProg));
  _missionClaimMask = hasRewards ? rewards.legacyClaimMask : prefs.getUChar("xmc", 0);
  // Research is indexed by species ID and therefore grows with DEX_COUNT.
  // A shorter old backup keeps its existing species scores at the front; newly
  // added species start at zero. A rollback keeps the prefix it understands.
  loadPrefixBlob(prefs, "xres", _research, sizeof(_research));
  _observedDex = prefs.getShort("xobs", 0);
  _towerStreak = prefs.getUShort("xtws", 0);
  _towerBest = prefs.getUShort("xtwb", 0);
  if (prefs.getBytesLength("xtbf") == sizeof(_towerBuffs)) prefs.getBytes("xtbf", _towerBuffs, sizeof(_towerBuffs));
  _towerBuffPending = prefs.getBool("xtbp", false);
  if (prefs.getBytesLength("xtbc") == sizeof(_towerBuffChoices)) prefs.getBytes("xtbc", _towerBuffChoices, sizeof(_towerBuffChoices));
  for (uint8_t i = 0; i < 3; i++) if (_towerBuffChoices[i] >= TBUFF_COUNT) _towerBuffChoices[i] = i;
  _bossWinMask = prefs.getUInt("xbwm", 0);
  _bossRewardKind = prefs.getUChar("xbwk", REWARD_ITEM);
  _bossRewardId = prefs.getUChar("xbwi", 0);
  _bossRewardCount = prefs.getUChar("xbwc", 0);
  _rivalWins = prefs.getUShort("xrvw", 0);
  _rivalLosses = prefs.getUShort("xrvl", 0);
  _rivalNextEpoch = prefs.getUInt("xrve", 0);
  _rivalNextMinute = prefs.getUInt("xrvm", 0);
  _rivalRewardKind = prefs.getUChar("xrvk", REWARD_ITEM);
  _rivalRewardId = prefs.getUChar("xrvi", 0);
  _rivalRewardCount = prefs.getUChar("xrvc", 0);
  _rivalSpecial = prefs.getUChar("xrvs", RIVSPEC_NONE);
  if (_rivalSpecial > RIVSPEC_TREASURE_RACE) _rivalSpecial = RIVSPEC_NONE;
  _rivalTradeWant = prefs.getUChar("xrvq", T_NORMAL);
  _rivalTradeGive = prefs.getUChar("xrvg", T_FIRE);
  if (_rivalTradeWant >= TYPE_COUNT) _rivalTradeWant = T_NORMAL;
  if (_rivalTradeGive >= TYPE_COUNT) _rivalTradeGive = T_FIRE;
  _rivalSpecialSerial = prefs.getUShort("xrvsr", 0);
  _eventId = prefs.getUChar("xevt", 0);
  _eventRewardKind = prefs.getUChar("xerk", 0);
  _eventRewardId = prefs.getUChar("xerid", 0);
  _eventRewardCount = prefs.getUChar("xerc", 0);
  _lastEventMinute = prefs.getUInt("xelast", 0);

  if (hasLatest) {
    _eventDay = latest.eventDay; _eventCount = latest.eventCount;
    _challengeStage = latest.challengeStage;
    _lastEventMinute = latest.lastEventMinute;
    _eventId = latest.eventId; _eventRewardKind = latest.eventKind;
    _eventRewardId = latest.eventRewardId; _eventRewardCount = latest.eventRewardCount;
  } else {
    // Old pending expeditions retain their deadline and ready reward. Their
    // former type is no longer a gameplay modifier.
    _exploreType = 0;
  }
  if (_exploreType > 2) _exploreType = 0;
  _towerBuffPending = false;
  memset(_towerBuffs, 0, sizeof(_towerBuffs));
  // v3.100.0: one-time compact-inventory migration is detected by the stored
  // xitem blob length. Keep legacy slots untouched as a rollback mirror, while
  // seeding the new consolidated counters exactly once. A v3.100.0 save writes
  // the longer blob, so this never runs twice.
  if (migrateCompactItems) {
    uint16_t train = (uint16_t)_items[XITEM_ATK] + _items[XITEM_DEF] + _items[XITEM_SPE];
    uint16_t care  = (uint16_t)_items[XITEM_VITAL] + _items[XITEM_ENERGY];
    uint16_t iv    = (uint16_t)_items[XITEM_IV_ATK] + _items[XITEM_IV_DEF] +
                     _items[XITEM_IV_SPE] + _items[XITEM_IV_HP];
    _items[XITEM_TRAIN] = train > 99 ? 99 : (uint8_t)train;
    _items[XITEM_CARE]  = care  > 99 ? 99 : (uint8_t)care;
    _items[XITEM_IV]    = iv    > 99 ? 99 : (uint8_t)iv;
  }
  // Old legacy counters are mirrors, not a second copy of consolidated items.
  // Retire only the map/chest mechanics; preserve unclaimed rewards.
  convertLegacyRewards();
  if (!hasLatest || migrateCompactItems || _saveDirty) saveNow();
}

void GameExtras::save() {
  if (_saveBatchDepth) {
    _saveDirty = true;
    return;
  }
  saveNow();
}

void GameExtras::saveNow() {
  RewardProgress rewards;
  memset(&rewards, 0, sizeof(rewards));
  rewards.dailyCareDay = _dailyCareRewardDay;
  rewards.legacyClaimMask = _missionClaimMask;
  memcpy(rewards.items, _items, sizeof(rewards.items));
  memcpy(rewards.tms, _tms, sizeof(_tms));
  rewards.exploreEndEpoch = _exploreEndEpoch;
  rewards.exploreEndMinute = _exploreEndMinute;
  rewards.exploreActive = _exploreActive;
  rewards.exploreReady = _exploreReady;
  rewards.exploreMatch = _exploreMatch;
  rewards.exploreType = _exploreType;
  rewards.exploreWeather = _exploreWeather;
  rewards.exploreRewardKind = _exploreRewardKind;
  rewards.exploreRewardId = _exploreRewardId;
  rewards.exploreRewardCount = _exploreRewardCount;
  rewards.mapPieces = _mapPieces;
  rewards.treasureState = _treasureState;
  rewards.treasureRewardKind = _treasureRewardKind;
  rewards.treasureRewardId = _treasureRewardId;
  rewards.treasureRewardCount = _treasureRewardCount;
  RewardProgress112 latest{};
  latest.base = rewards;
  latest.xp = _items[XITEM_EXP]; latest.challengeStage = _challengeStage;
  latest.eventDay = _eventDay; latest.eventCount = _eventCount;
  latest.lastEventMinute = _lastEventMinute; latest.eventId = _eventId;
  latest.eventKind = _eventRewardKind; latest.eventRewardId = _eventRewardId;
  latest.eventRewardCount = _eventRewardCount;
  if (prefs.putBytes("xrew112", &latest, sizeof(latest)) != sizeof(latest)) {
    _saveDirty = true;
    return;
  }
  _saveDirty = false;
  prefs.putBytes("xrewards", &rewards, sizeof(rewards)); // rollback mirror
  prefs.putBytes("xitem", _items, sizeof(_items));
  prefs.putBytes("xtm", _tms, sizeof(_tms));
  prefs.putBool("xshb", _shinyBoost);
  prefs.putBool("xepa", _exploreActive);
  prefs.putBool("xepr", _exploreReady);
  prefs.putBool("xepm", _exploreMatch);
  prefs.putUChar("xept", _exploreType);
  prefs.putUInt("xepe", _exploreEndEpoch);
  prefs.putUInt("xepn", _exploreEndMinute);
  prefs.putUChar("xepk", _exploreRewardKind);
  prefs.putUChar("xepi", _exploreRewardId);
  prefs.putUChar("xepc", _exploreRewardCount);
  prefs.putUChar("xepw", _exploreWeather);
  prefs.putUChar("xmap", _mapPieces);
  prefs.putUChar("xtrs", _treasureState);
  prefs.putUChar("xtrk", _treasureRewardKind);
  prefs.putUChar("xtri", _treasureRewardId);
  prefs.putUChar("xtrc", _treasureRewardCount);
  prefs.putUInt("xmd", _missionDay);
  prefs.putBytes("xmk", _missionKind, sizeof(_missionKind));
  prefs.putBytes("xmp", _missionProg, sizeof(_missionProg));
  prefs.putUChar("xmc", _missionClaimMask);
  prefs.putBytes("xres", _research, sizeof(_research));
  prefs.putShort("xobs", _observedDex);
  prefs.putUShort("xtws", _towerStreak);
  prefs.putUShort("xtwb", _towerBest);
  prefs.putBytes("xtbf", _towerBuffs, sizeof(_towerBuffs));
  prefs.putBool("xtbp", _towerBuffPending);
  prefs.putBytes("xtbc", _towerBuffChoices, sizeof(_towerBuffChoices));
  prefs.putUInt("xbwm", _bossWinMask);
  prefs.putUChar("xbwk", _bossRewardKind);
  prefs.putUChar("xbwi", _bossRewardId);
  prefs.putUChar("xbwc", _bossRewardCount);
  prefs.putUShort("xrvw", _rivalWins);
  prefs.putUShort("xrvl", _rivalLosses);
  prefs.putUInt("xrve", _rivalNextEpoch);
  prefs.putUInt("xrvm", _rivalNextMinute);
  prefs.putUChar("xrvk", _rivalRewardKind);
  prefs.putUChar("xrvi", _rivalRewardId);
  prefs.putUChar("xrvc", _rivalRewardCount);
  prefs.putUChar("xrvs", _rivalSpecial);
  prefs.putUChar("xrvq", _rivalTradeWant);
  prefs.putUChar("xrvg", _rivalTradeGive);
  prefs.putUShort("xrvsr", _rivalSpecialSerial);
  prefs.putUChar("xevt", _eventId);
  prefs.putUChar("xerk", _eventRewardKind);
  prefs.putUChar("xerid", _eventRewardId);
  prefs.putUChar("xerc", _eventRewardCount);
  prefs.putUInt("xelast", _lastEventMinute);
}

void GameExtras::beginBatch() {
  if (_saveBatchDepth < 255) _saveBatchDepth++;
}

void GameExtras::endBatch(bool flushNow) {
  if (_saveBatchDepth) _saveBatchDepth--;
  if (_saveBatchDepth == 0 && _saveDirty && flushNow) saveNow();
}

void GameExtras::flushPendingSave() {
  if (_saveBatchDepth == 0 && _saveDirty) saveNow();
}

uint32_t GameExtras::dayFor(const Pet &pet) const {
  if (pet.lastSeenEpoch) return pet.lastSeenEpoch / 86400UL;
  return 1UL + pet.ageMinutes / 1440UL;
}

bool GameExtras::collectLegacyMissions(const Pet &pet) {
  if (!_missionDay) return false;
  static constexpr uint8_t goals[] = {3, 2, 2, 1, 2, 5};
  bool granted = false;
  for (uint8_t i = 0; i < 3; i++) {
    const uint8_t bit = 1u << i;
    const uint8_t kind = _missionKind[i];
    if ((_missionClaimMask & bit) || kind >= sizeof(goals) || _missionProg[i] < goals[kind]) continue;

    // Read the old reward formula for completed, unclaimed missions only.
    uint8_t *count;
    if ((_missionDay + i * 3UL) % 4UL == 0) {
      const uint8_t type = pet.speciesId >= 1 && pet.speciesId <= DEX_COUNT ?
                           creatureType1(pet.speciesId) : (_missionDay + i) % TYPE_COUNT;
      count = &_tms[type < TYPE_COUNT ? type : T_NORMAL];
    } else {
      const uint8_t roll = (_missionDay * 7UL + i * 11UL) % 15UL;
      const uint8_t item = roll == 0 ? XITEM_SHINY : (roll % 2 ? XITEM_CARE : XITEM_TRAIN);
      count = &_items[item];
    }
    if (*count >= 99) continue;
    ++*count;
    _missionClaimMask |= bit;
    granted = true;
  }
  return granted;
}

void GameExtras::recordDailyCare(const Pet &pet) {
  if (!isCreatureId(pet.speciesId) || pet.sleeping || pet.ceremony != CER_NONE) return;
  uint8_t notice = collectLegacyMissions(pet) ? CARE_REWARD_LEGACY : 0;
  const uint32_t day = dayFor(pet);
  if (day > _dailyCareRewardDay && _items[XITEM_CARE] < 99) {
    _dailyCareRewardDay = day;
    ++_items[XITEM_CARE];
    notice |= CARE_REWARD_DAILY;
  }
  if (!notice) return;
  _careRewardNotice |= notice;
  save();
}

uint8_t GameExtras::takeCareRewardNotice() {
  if (_saveDirty) return 0;
  const uint8_t notice = _careRewardNotice;
  _careRewardNotice = 0;
  return notice;
}

const char *GameExtras::itemNameKo(uint8_t id) const {
  static const char *const N[XITEM_COUNT] = {
    "공격사탕", "방어사탕", "스피드사탕", "활력사탕", "반짝부적", "기력사탕",
    "공격개체열매", "방어개체열매", "스피드개체열매", "체력개체열매", "금빛왕관", "샤이니열매",
    "훈련사탕", "회복사탕", "개체열매", "경험치사탕"
  };
  return id < XITEM_COUNT ? N[id] : "아이템";
}

const char *GameExtras::itemEffectKo(uint8_t id) const {
  static const char *const N[XITEM_COUNT] = {
    "공격 훈련 +8", "방어 훈련 +8", "스피드 훈련 +8", "기력·행복 회복", "다음 알 Shiny 2배", "기력 +70",
    "공격 개체값 +1", "방어 개체값 +1", "스피드 개체값 +1", "체력 개체값 +1", "모든 개체값 +1", "현재 포켓몬/디지몬을 Shiny로 변화",
    "능력 하나를 골라 훈련 +8", "기력·행복·포만 회복", "개체값 하나를 골라 +1", "레벨 +1"
  };
  return id < XITEM_COUNT ? N[id] : "";
}

void GameExtras::giveItem(uint8_t id, uint8_t count) {
  if (id >= XITEM_COUNT || !count) return;
  _items[id] = satAdd8(_items[id], count, id == XITEM_EXP ? 255 : 99);
  save();
}

void GameExtras::giveTm(uint8_t type, uint8_t count) {
  if (type >= TYPE_COUNT || !count) return;
  // Keep the historic array as storage buckets, but all TMs are fungible.
  for (uint8_t n=0;n<TYPE_COUNT && count;++n) {
    uint8_t i=(type+n)%TYPE_COUNT;
    uint8_t take=min<uint16_t>(count, 99-_tms[i]);
    _tms[i]+=take; count-=take;
  }
  save();
}

uint16_t GameExtras::totalTmCount() const {
  uint16_t total = 0; for (uint8_t n : _tms) total += n; return total;
}

bool GameExtras::consumeTm(uint8_t type) {
  if (type >= TYPE_COUNT || !totalTmCount()) return false;
  if (!_tms[type]) for (uint8_t i=0;i<TYPE_COUNT;++i) if (_tms[i]) { type=i; break; }
  --_tms[type]; convertLegacyRewards(); save(); return true;
}

bool GameExtras::applyItem(uint8_t id, Pet &pet, uint8_t option) {
  if (id >= XITEM_COUNT || !_items[id] || pet.isEgg() || pet.ceremony != CER_NONE) return false;
  bool used = false;
  switch (id) {
    case XITEM_EXP:
      if (pet.frozen || pet.level() >= MAX_LEVEL) return false;
      if (pet.levelMinutes == LEVEL_MINUTES_UNSET) pet.levelMinutes = pet.levelClockMinutes();
      GrowthClock::advance(pet.levelMinutes, pet.sleepLevelRemainder, GROWTH_AWAKE_MINUTES_PER_LEVEL, false);
      pet.checkLearnGates();
      used = true;
      break;
    case XITEM_ATK: {
      uint8_t before = pet.trAtk;
      pet.trAtk = (uint8_t)min<uint16_t>((uint16_t)pet.trAtk + 8, pet.trMaxAtk());
      used = pet.trAtk != before;
      break;
    }
    case XITEM_DEF: {
      uint8_t before = pet.trDef;
      pet.trDef = (uint8_t)min<uint16_t>((uint16_t)pet.trDef + 8, pet.trMaxDef());
      used = pet.trDef != before;
      break;
    }
    case XITEM_SPE: {
      uint8_t before = pet.trSpe;
      pet.trSpe = (uint8_t)min<uint16_t>((uint16_t)pet.trSpe + 8, pet.trMaxSpe());
      used = pet.trSpe != before;
      break;
    }
    case XITEM_VITAL: {
      uint8_t e0 = pet.energy, j0 = pet.joy, f0 = pet.fullness;
      pet.energy = (uint8_t)min<int>(100, pet.energy + 40);
      pet.joy = (uint8_t)min<int>(100, pet.joy + 12);
      pet.fullness = (uint8_t)min<int>(100, pet.fullness + 8);
      used = (e0 != pet.energy || j0 != pet.joy || f0 != pet.fullness);
      break;
    }
    case XITEM_SHINY:
      if (!_shinyBoost) { _shinyBoost = true; used = true; }
      break;
    case XITEM_ENERGY: {
      uint8_t e0 = pet.energy;
      pet.energy = (uint8_t)min<int>(100, pet.energy + 70);
      used = pet.energy != e0;
      break;
    }
    case XITEM_IV_ATK:
      if (pet.ivAtk < 31) { pet.ivAtk++; used = true; }
      break;
    case XITEM_IV_DEF:
      if (pet.ivDef < 31) { pet.ivDef++; used = true; }
      break;
    case XITEM_IV_SPE:
      if (pet.ivSpe < 31) { pet.ivSpe++; used = true; }
      break;
    case XITEM_IV_HP:
      if (pet.ivHp < 31) { pet.ivHp++; used = true; }
      break;
    case XITEM_GOLD_CROWN: {
      bool any = false;
      if (pet.ivAtk < 31) { pet.ivAtk++; any = true; }
      if (pet.ivDef < 31) { pet.ivDef++; any = true; }
      if (pet.ivSpe < 31) { pet.ivSpe++; any = true; }
      if (pet.ivHp  < 31) { pet.ivHp++;  any = true; }
      used = any;
      break;
    }
    case XITEM_SHINY_BERRY:
      // Unlike XITEM_SHINY (the next-egg boost), this berry changes the living
      // companion immediately. Pet owns Pokedex registration internally;
      // GameExtras must never call Pet::registerSpecies(), which is private.
      used = pet.makeCurrentShiny();
      break;
    case XITEM_TRAIN: {
      if (option > 3) break;
      uint8_t *v = option == 0 ? &pet.trAtk : option == 1 ? &pet.trDef :
                   option == 2 ? &pet.trSpe : &pet.trHp;
      uint8_t cap = option == 0 ? pet.trMaxAtk() : option == 1 ? pet.trMaxDef() :
                    option == 2 ? pet.trMaxSpe() : pet.trMaxHp();
      uint8_t before = *v;
      *v = (uint8_t)min<uint16_t>((uint16_t)*v + 8, cap);
      used = *v != before;
      break;
    }
    case XITEM_CARE: {
      uint8_t e0 = pet.energy, j0 = pet.joy, f0 = pet.fullness;
      pet.energy = (uint8_t)min<int>(100, pet.energy + 65);
      pet.joy = (uint8_t)min<int>(100, pet.joy + 10);
      pet.fullness = (uint8_t)min<int>(100, pet.fullness + 8);
      used = e0 != pet.energy || j0 != pet.joy || f0 != pet.fullness;
      break;
    }
    case XITEM_IV:
      if (option == 0 && pet.ivAtk < 31) { pet.ivAtk++; used = true; }
      else if (option == 1 && pet.ivDef < 31) { pet.ivDef++; used = true; }
      else if (option == 2 && pet.ivSpe < 31) { pet.ivSpe++; used = true; }
      else if (option == 3 && pet.ivHp < 31) { pet.ivHp++; used = true; }
      break;
  }
  if (!used) return false;
  _items[id]--;
  return true;
}

bool GameExtras::useItem(uint8_t id, Pet &pet, uint8_t option){return useItems(id,pet,option,1)!=0;}
uint8_t GameExtras::useItems(uint8_t id,Pet &pet,uint8_t option,uint8_t limit){
  if(id==XITEM_EXP)return useExperienceCandy(pet,limit);
  uint8_t count=0;while(count<limit&&applyItem(id,pet,option))++count;
  if(count){convertLegacyRewards();pet.saveNow();save();}return count;
}

uint8_t GameExtras::useExperienceCandy(Pet &pet, uint8_t limit) {
  if (pet.isEgg() || pet.frozen || pet.ceremony != CER_NONE || pet.level() >= MAX_LEVEL) return 0;
  uint8_t count = min<uint8_t>(limit, _items[XITEM_EXP]);
  count = min<uint8_t>(count, MAX_LEVEL - pet.level());
  if (!count) return 0;
  if (pet.levelMinutes == LEVEL_MINUTES_UNSET) pet.levelMinutes = pet.levelClockMinutes();
  GrowthClock::advance(pet.levelMinutes, pet.sleepLevelRemainder, (uint32_t)GROWTH_AWAKE_MINUTES_PER_LEVEL * count, false);
  pet.checkLearnGates();
  _items[XITEM_EXP] -= count;
  convertLegacyRewards();
  pet.saveNow();
  save();
  return count;
}

bool GameExtras::consumeShinyBoostForEgg() {
  if (!_shinyBoost) return false;
  _shinyBoost = false;
  save();
  return true;
}


// ---------- weather ----------

uint8_t GameExtras::weatherId(const Pet &pet) const {
  // Three-hour blocks keep weather noticeable without changing every time the
  // user opens a screen. Hash the block so consecutive blocks do not just walk
  // through the enum in a predictable order.
  uint32_t block = pet.lastSeenEpoch ? pet.lastSeenEpoch / 10800UL : pet.ageMinutes / 180UL;
  uint32_t x = block ^ 0x6D2B79F5UL;
  x ^= x >> 15; x *= 0x2C1B3C6DUL; x ^= x >> 12; x *= 0x297A2D39UL; x ^= x >> 15;
  return (uint8_t)(x % WEATHER_ACTIVE_COUNT);
}

const char *GameExtras::weatherNameKo(uint8_t id) const {
  static const char *const N[WEATHER_ACTIVE_COUNT] = { "맑음", "비", "눈", "모래바람", "뇌우" };
  return id < WEATHER_ACTIVE_COUNT ? N[id] : "맑음";
}

const char *GameExtras::weatherEffectKo(uint8_t id) const {
  (void)id; return "배경 연출";
}

bool GameExtras::weatherBoostsType(uint8_t weather, uint8_t type) const {
  if (type >= TYPE_COUNT) return false;
  switch (weather) {
    case WEATHER_CLEAR: return type == T_FIRE || type == T_GRASS || type == T_FAIRY;
    case WEATHER_RAIN:  return type == T_WATER;
    case WEATHER_SNOW:  return type == T_ICE;
    case WEATHER_SAND:  return type == T_GROUND || type == T_ROCK || type == T_STEEL;
    case WEATHER_STORM: return type == T_ELECTRIC || type == T_FLYING;
    default: return false;
  }
}

void GameExtras::applyWeatherToCombatant(Combatant &c, uint8_t weather) const {
  // Weather remains visual only, not a hidden stat modifier.
  (void)c; (void)weather;
}

// ---------- type exploration ----------

const char *GameExtras::explorationRegionKo(uint8_t region) const {
  static const char *const names[]={"숲", "동굴", "유적"};
  return names[region<3?region:0];
}

bool GameExtras::startExploration(uint8_t type, const Pet &pet) {
  if (type >= 3 || _exploreActive || _exploreReady ||
      !isCreatureId(pet.speciesId) || pet.ceremony != CER_NONE || pet.frozen) return false;
  static const uint16_t durations[]={15,30,60};
  const uint16_t mins=durations[type];
  _exploreType=type; _exploreMatch=false; _exploreWeather=WEATHER_CLEAR;
  _exploreActive=true; _exploreReady=false; _exploreRewardCount=0;
  _exploreEndEpoch=pet.lastSeenEpoch ? pet.lastSeenEpoch+(uint32_t)mins*60UL : 0;
  _exploreEndMinute=pet.ageMinutes+mins;
  save(); return true;
}

uint16_t GameExtras::explorationMinutesLeft(const Pet &pet) const {
  if (!_exploreActive || _exploreReady) return 0;
  if (_exploreEndEpoch && pet.lastSeenEpoch) {
    if (pet.lastSeenEpoch >= _exploreEndEpoch) return 0;
    uint32_t sec = _exploreEndEpoch - pet.lastSeenEpoch;
    return (uint16_t)((sec + 59UL) / 60UL);
  }
  if (pet.ageMinutes >= _exploreEndMinute) return 0;
  uint32_t m = _exploreEndMinute - pet.ageMinutes;
  return m > 65535UL ? 65535 : (uint16_t)m;
}

void GameExtras::rollExplorationReward(Pet &pet) {
  _exploreRewardKind=REWARD_ITEM; _exploreRewardId=XITEM_EXP;
  _exploreRewardCount=1+_exploreType;
  // Optional bonus replaces only the secondary reward, never the guaranteed candy.
  const int roll=random(100);
  if (roll < 25) {
    _exploreRewardCount=1;
    if (_exploreType==0) _exploreRewardId=XITEM_CARE;
    else if (_exploreType==1) _exploreRewardId=random(2)?XITEM_TRAIN:XITEM_IV;
    else if (random(10)==0) _exploreRewardId=XITEM_SHINY;
    else { _exploreRewardKind=REWARD_TM; _exploreRewardId=rewardTypeFor(pet); }
  }
}

void GameExtras::updateExploration(Pet &pet) {
  if (!_exploreActive || _exploreReady) return;
  if (explorationMinutesLeft(pet)) return;
  _exploreActive = false;
  _exploreReady = true;
  rollExplorationReward(pet);
  save();
}

bool GameExtras::claimExploration(Pet &pet) {
  updateExploration(pet);
  if (!_exploreReady) return false;
  const uint16_t xpNeed = (_exploreRewardKind==REWARD_ITEM && _exploreRewardId==XITEM_EXP) ? _exploreRewardCount :
       (1+_exploreType+(_exploreRewardKind==REWARD_MAP?_exploreRewardCount:0));
  if (_items[XITEM_EXP]+xpNeed>255) return false;
  if (_exploreRewardKind==REWARD_TM && totalTmCount()+_exploreRewardCount>99*TYPE_COUNT) return false;
  if (_exploreRewardKind==REWARD_ITEM && _exploreRewardId!=XITEM_EXP &&
      (_exploreRewardId>=XITEM_COUNT || _items[_exploreRewardId]+_exploreRewardCount>99)) return false;
  beginBatch();
  if (_exploreRewardKind == REWARD_TM) giveTm(_exploreRewardId, _exploreRewardCount);
  else if (_exploreRewardKind == REWARD_MAP) giveMapPiece(_exploreRewardCount);
  else giveItem(_exploreRewardId, _exploreRewardCount);
  if (_exploreRewardKind != REWARD_ITEM || _exploreRewardId != XITEM_EXP) giveItem(XITEM_EXP, 1+_exploreType);
  _exploreReady = false;
  _exploreRewardCount = 0;
  _exploreEndEpoch = 0;
  _exploreEndMinute = 0;
  save();
  endBatch();
  return true;
}

// ---------- treasure map ----------

void GameExtras::giveMapPiece(uint8_t count) {
  // All old reward callers now award a candy instead of starting a new map chain.
  giveItem(XITEM_EXP,count);
}

void GameExtras::convertLegacyRewards() {
  bool changed=false;
  // Preserve excess map pieces until the player makes room in the candy stack.
  uint8_t take=min<uint16_t>(_mapPieces,255-_items[XITEM_EXP]);
  if (take) { _mapPieces-=take; _items[XITEM_EXP]+=take; changed=true; }
  if (_treasureState==1 && _items[XITEM_EXP]<=252) {
    _items[XITEM_EXP]+=3; _treasureState=0; changed=true;
  }
  if (_treasureState==2 && _treasureRewardCount) {
    uint8_t id=_treasureRewardKind==REWARD_MAP?XITEM_EXP:_treasureRewardId;
    if (_treasureRewardKind==REWARD_TM && totalTmCount()+_treasureRewardCount<=99*TYPE_COUNT) {
      beginBatch(); giveTm(_treasureRewardId,_treasureRewardCount); endBatch(false);
      _treasureState=0; _treasureRewardCount=0; changed=true;
    } else if (_treasureRewardKind!=REWARD_TM && id<XITEM_COUNT &&
               _items[id]+_treasureRewardCount<=(id==XITEM_EXP?255:99)) {
      _items[id]+=_treasureRewardCount; _treasureState=0; _treasureRewardCount=0; changed=true;
    }
  }
  if (changed) _saveDirty=true;
}

bool GameExtras::chooseTreasureChest(uint8_t chest, const Pet &pet) {
  if (chest >= 3 || _treasureState == 2 || (!_treasureState && !mapComplete())) return false;
  // Old saves can already have spent the fragments to reach state 1.
  if (!treasureChoosing()) _mapPieces -= 3;
  _treasureState = 2;
  _treasureRewardCount = 1;
  if (chest == 0) {
    // Growth chest: guaranteed bulk training supplies.
    static const uint8_t GROWTH[2] = { XITEM_TRAIN, XITEM_CARE };
    _treasureRewardKind = REWARD_ITEM;
    _treasureRewardId = GROWTH[random(2)];
    _treasureRewardCount = (uint8_t)(2 + random(2));
  } else if (chest == 1) {
    // Sparkle chest: the best Shiny-charmer, but can still contain useful candy.
    if (random(100) < 48) {
      _treasureRewardKind = REWARD_ITEM;
      _treasureRewardId = XITEM_SHINY;
    } else {
      _treasureRewardKind = REWARD_ITEM;
      _treasureRewardId = XITEM_CARE;
      _treasureRewardCount = 2;
    }
  } else {
    // Technique chest: two TMs, usually matching the active creature's type.
    _treasureRewardKind = REWARD_TM;
    if (isCreatureId(pet.speciesId) && random(100) < 70)
      _treasureRewardId = creatureType1(pet.speciesId);
    else
      _treasureRewardId = (uint8_t)random(TYPE_COUNT);
    _treasureRewardCount = 2;
  }
  save();
  return true;
}

bool GameExtras::claimTreasure() {
  if (_treasureState != 2 || !_treasureRewardCount) return false;
  beginBatch();
  if (_treasureRewardKind == REWARD_TM) giveTm(_treasureRewardId, _treasureRewardCount);
  else if (_treasureRewardKind == REWARD_MAP) giveMapPiece(_treasureRewardCount);
  else giveItem(_treasureRewardId, _treasureRewardCount);
  _treasureState = 0;
  _treasureRewardCount = 0;
  save();
  endBatch();
  return true;
}

uint8_t GameExtras::bestTmMove(const Pet &pet, uint8_t type) const {
  if (type >= TYPE_COUNT || pet.isEgg()) return 0;
  uint8_t best = 0;
  int bestScore = -9999;
  // Early creatures receive a useful but not endgame-sized move. The cap rises
  // with level; at high levels the classic 90-ish power TMs become eligible.
  int cap = 45 + pet.level() / 2;
  if (cap > 105) cap = 105;
  for (uint8_t mv = 1; mv < MOVE_COUNT; mv++) {
    const MoveEntry &m = MOVE_TBL[mv];
    if (m.type != type || pet.knowsMove(mv)) continue;
    int score;
    if (m.cat == MC_STATUS) score = 12;
    else {
      if (m.power > cap) continue;
      score = 30 + m.power;
      if (m.acc && m.acc < 80) score -= 15;
      if (m.effect == EF_RECHARGE) score -= 30;
      if (m.effect == EF_RECOIL) score -= 12;
    }
    if (score > bestScore) { bestScore = score; best = mv; }
  }
  // If a very low level has no attack under the cap, allow the weakest attack.
  if (!best) {
    int weak = 9999;
    for (uint8_t mv = 1; mv < MOVE_COUNT; mv++) {
      const MoveEntry &m = MOVE_TBL[mv];
      if (m.type != type || m.cat == MC_STATUS || !m.power || pet.knowsMove(mv)) continue;
      if (m.power < weak) { weak = m.power; best = mv; }
    }
  }
  return best;
}

void GameExtras::rollEvent(Pet &pet) {
  _eventId=random(2)?1:4;
  _eventRewardKind=REWARD_ITEM; _eventRewardCount=1;
  const uint8_t roll=random(100);
  _eventRewardId=roll<50?XITEM_EXP:roll<80?XITEM_CARE:roll<95?XITEM_TRAIN:XITEM_IV;
  save();
}

void GameExtras::update(Pet &pet, bool allowEvent) {
  updateExploration(pet);
  if (allowEvent && _exploreReady) claimExploration(pet);
  if (!allowEvent || _eventId || pet.isEgg() || pet.sleeping || pet.frozen || pet.ceremony!=CER_NONE) return;
  const uint32_t day=dayFor(pet);
  if (day>_eventDay) { _eventDay=day; _eventCount=0; }
  if (pet.ageMinutes<_lastEventMinute) _lastEventMinute=pet.ageMinutes;
  if (_eventCount>=2 || pet.ageMinutes-_lastEventMinute<180) return;
  _lastEventMinute=pet.ageMinutes;
  if (random(100)<50) { ++_eventCount; rollEvent(pet); } else save();
}

const char *GameExtras::eventTitleKo() const {
  static const char *const N[9] = {"", "반짝이는 상자!", "트레이너의 선물", "별빛 조각 발견!", "수상한 열매나무", "훈련 흔적 발견", "이상한 기계", "낡은 지도 조각!", "개체 훈련 키트!"};
  return _eventId < 9 ? N[_eventId] : "랜덤 이벤트";
}

const char *GameExtras::eventTextKo() const {
  static const char *const N[9] = {"", "안에서 육성 아이템을 찾았다.", "지나가던 트레이너가 선물을 건넸다.", "반짝이는 기운이 담긴 조각이다.", "튼튼해질 것 같은 열매가 열렸다.", "누군가 남긴 훈련 도구를 찾았다.", "타입의 힘이 담긴 장치를 발견했다.", "세 조각을 모으면 숨겨진 보물을 찾을 수 있다.", "포켓몬의 개체값을 단련하는 희귀 도구다."};
  return _eventId < 9 ? N[_eventId] : "무언가를 발견했다.";
}

const char *GameExtras::eventChoiceKo(uint8_t choice) const {
  (void)choice; return "보상 받기";
}

bool GameExtras::resolveEvent(uint8_t choice, Pet &pet, char *outcome, size_t outcomeSize) {
  (void)pet;
  if (!_eventId || choice!=0) return false;

  beginBatch();
  if (_eventRewardKind==REWARD_TM) giveTm(_eventRewardId,_eventRewardCount);
  else if (_eventRewardKind==REWARD_MAP) giveMapPiece(_eventRewardCount);
  else giveItem(_eventRewardId,_eventRewardCount);
  if (outcome && outcomeSize) snprintf(outcome,outcomeSize,"선물을 가방에 보관했어요!");
  _eventId=0; _eventRewardCount=0; save(); endBatch(true); return true;
}

void GameExtras::claimEvent() {
  if (!_eventId) return;
  if (_eventRewardKind == REWARD_TM) giveTm(_eventRewardId, _eventRewardCount);
  else if (_eventRewardKind == REWARD_MAP) giveMapPiece(_eventRewardCount);
  else giveItem(_eventRewardId, _eventRewardCount);
  _eventId = 0; _eventRewardCount = 0; save();
}

const char *GameExtras::towerBuffNameKo(uint8_t id) const {
  static const char *const N[TBUFF_COUNT] = { "공격 강화", "수비 강화", "속도 강화", "체력 강화", "균형 강화" };
  return id < TBUFF_COUNT ? N[id] : "강화";
}

const char *GameExtras::towerBuffEffectKo(uint8_t id) const {
  static const char *const N[TBUFF_COUNT] = {
    "공격 +8%", "방어 +8%", "스피드 +10%", "최대 HP +12%", "모든 능력 +4%"
  };
  return id < TBUFF_COUNT ? N[id] : "";
}

void GameExtras::rollTowerBuffChoices() {
  uint8_t pool[TBUFF_COUNT];
  for (uint8_t i = 0; i < TBUFF_COUNT; i++) pool[i] = i;
  for (uint8_t i = 0; i < 3; i++) {
    uint8_t j = (uint8_t)random(i, TBUFF_COUNT);
    uint8_t t = pool[i]; pool[i] = pool[j]; pool[j] = t;
    _towerBuffChoices[i] = pool[i];
  }
  _towerBuffPending = true;
}

bool GameExtras::chooseTowerBuff(uint8_t choiceIndex) {
  if (!_towerBuffPending || choiceIndex >= 3) return false;
  uint8_t id = _towerBuffChoices[choiceIndex];
  if (id >= TBUFF_COUNT) return false;
  if (_towerBuffs[id] < 5) _towerBuffs[id]++;
  _towerBuffPending = false;
  save();
  return true;
}

void GameExtras::applyTowerBuffs(Combatant &c) const {
  auto mul = [](uint16_t v, uint16_t pct) -> uint16_t {
    uint32_t n = (uint32_t)v * pct / 100UL;
    return n > 65535UL ? 65535 : (uint16_t)(n ? n : 1);
  };
  uint16_t atkPct = 100 + _towerBuffs[TBUFF_POWER] * 8 + _towerBuffs[TBUFF_BALANCE] * 4;
  uint16_t defPct = 100 + _towerBuffs[TBUFF_GUARD] * 8 + _towerBuffs[TBUFF_BALANCE] * 4;
  uint16_t spePct = 100 + _towerBuffs[TBUFF_SPEED] * 10 + _towerBuffs[TBUFF_BALANCE] * 4;
  uint16_t hpPct  = 100 + _towerBuffs[TBUFF_HP] * 12 + _towerBuffs[TBUFF_BALANCE] * 4;
  c.base[SI_ATK] = mul(c.base[SI_ATK], atkPct);
  c.base[SI_DEF] = mul(c.base[SI_DEF], defPct);
  c.base[SI_SPA] = c.base[SI_ATK];
  c.base[SI_SPD] = c.base[SI_DEF];
  c.base[SI_SPE] = mul(c.base[SI_SPE], spePct);
  c.maxHp = mul(c.maxHp, hpPct);
  c.hp = c.maxHp;
}

void GameExtras::towerWin(Pet &pet) {
  (void)pet; // legacy entry; unified result handles streak and rewards
  giveItem(XITEM_EXP,1);
}

void GameExtras::challengeResult(bool won) {
  if (won) {
    if (_challengeStage<65535) ++_challengeStage;
    if (_towerStreak<9999) ++_towerStreak;
    if (_towerBest<_towerStreak) _towerBest=_towerStreak;
  } else _towerStreak=0;
  _towerBuffPending=false; memset(_towerBuffs,0,sizeof(_towerBuffs)); save();
}

void GameExtras::towerLose() {
  if (!_towerStreak && !_towerBuffPending) return;
  _towerStreak = 0;
  memset(_towerBuffs, 0, sizeof(_towerBuffs));
  _towerBuffPending = false;
  save();
}

uint8_t GameExtras::bossType(const Pet &pet) const {
  uint32_t d = dayFor(pet);
  return (uint8_t)((d * 7UL + 3UL) % TYPE_COUNT);
}

void GameExtras::bossWin(uint8_t type) {
  if (type>=TYPE_COUNT) type=T_NORMAL;
  bool first=!bossDefeated(type); _bossWinMask|=1UL<<type;
  _bossRewardKind=REWARD_ITEM; _bossRewardId=XITEM_EXP;
  beginBatch(); uint8_t before=_items[XITEM_EXP]; giveItem(XITEM_EXP,2); _bossRewardCount=_items[XITEM_EXP]-before; if(first) giveTm(type,1); save(); endBatch();
}

// ---------- rival trainer ----------

// ---------- rival special events ----------

void GameExtras::ensureRivalSpecial(Pet &pet) {
  (void)pet; // no new special races or trades in the unified challenge

}

const char *GameExtras::rivalSpecialTitleKo() const {
  switch (_rivalSpecial) {
    case RIVSPEC_GIFT: return "라이벌의 선물";
    case RIVSPEC_TRADE: return "기술머신 교환";
    case RIVSPEC_TREASURE_RACE: return "보물 경쟁";
    default: return "특별 이벤트";
  }
}

const char *GameExtras::rivalSpecialTextKo() const {
  switch (_rivalSpecial) {
    case RIVSPEC_GIFT: return "민호가 탐험에서 찾은 물건을 건넸다.";
    case RIVSPEC_TRADE: return "서로 필요한 기술머신을 하나씩 바꾸자고 한다.";
    case RIVSPEC_TREASURE_RACE: return "누가 먼저 보물지도를 찾는지 승부하자고 한다!";
    default: return "";
  }
}

bool GameExtras::claimRivalGift() {
  if (_rivalSpecial != RIVSPEC_GIFT) return false;
  static const uint8_t G[3] = { XITEM_TRAIN, XITEM_CARE, XITEM_SHINY };
  uint8_t id = G[random(3)];
  giveItem(id, id == XITEM_SHINY ? 1 : (uint8_t)(1 + (random(100) < 25)));
  _rivalSpecial = RIVSPEC_NONE;
  save();
  return true;
}

bool GameExtras::acceptRivalTrade() {
  if (_rivalSpecial != RIVSPEC_TRADE || _rivalTradeWant >= TYPE_COUNT || _rivalTradeGive >= TYPE_COUNT) return false;
  if (!_tms[_rivalTradeWant]) return false;
  _tms[_rivalTradeWant]--;
  _tms[_rivalTradeGive] = satAdd8(_tms[_rivalTradeGive], 1);
  _rivalSpecial = RIVSPEC_NONE;
  save();
  return true;
}

void GameExtras::dismissRivalSpecial() {
  if (_rivalSpecial == RIVSPEC_NONE) return;
  _rivalSpecial = RIVSPEC_NONE;
  save();
}

uint8_t GameExtras::rivalStage(const Pet &pet) const {
  uint16_t progress = _rivalWins + _rivalLosses / 2 + pet.badgeCount(false) / 4 + _towerBest / 5;
  return progress > 9 ? 9 : (uint8_t)progress;
}

uint16_t GameExtras::rivalMinutesLeft(const Pet &pet) const {
  // Rival rematches are always scheduled 30 minutes ahead.  Older builds
  // trusted the RTC epoch first, so a clock correction/backwards jump could
  // turn a 30-minute cooldown into thousands of displayed minutes.  Accept
  // only remainders that can belong to the real cooldown and use the earliest
  // valid clock.  Stale/future-corrupt schedule data must never lock the user.
  static constexpr uint32_t RIVAL_COOLDOWN_MIN = 30UL;
  uint32_t best = 0xFFFFFFFFUL;

  if (_rivalNextMinute) {
    if (pet.ageMinutes >= _rivalNextMinute) return 0;
    uint32_t m = _rivalNextMinute - pet.ageMinutes;
    if (m <= RIVAL_COOLDOWN_MIN) best = m;
  }

  if (_rivalNextEpoch && pet.lastSeenEpoch) {
    if (pet.lastSeenEpoch >= _rivalNextEpoch) return 0;
    uint32_t sec = _rivalNextEpoch - pet.lastSeenEpoch;
    uint32_t m = (sec + 59UL) / 60UL;
    if (m <= RIVAL_COOLDOWN_MIN && m < best) best = m;
  }

  return best == 0xFFFFFFFFUL ? 0 : (uint16_t)best;
}

void GameExtras::rivalResult(bool playerWon, Pet &pet) {
  _rivalRewardCount=0;
  beginBatch();
  if (playerWon) {
    if (_rivalWins<9999) ++_rivalWins;
    _rivalRewardKind=REWARD_ITEM; _rivalRewardId=XITEM_EXP; uint8_t before=_items[XITEM_EXP];
    giveItem(XITEM_EXP,1); _rivalRewardCount=_items[XITEM_EXP]-before;
  } else if (_rivalLosses<9999) ++_rivalLosses;
  _rivalSpecial=RIVSPEC_NONE;
  _rivalNextEpoch=pet.lastSeenEpoch?pet.lastSeenEpoch+30UL*60UL:0;
  _rivalNextMinute=pet.ageMinutes+30UL; save(); endBatch();
}

void GameExtras::addResearch(int16_t dex, uint8_t amount) {
  if (dex < 1 || dex > DEX_COUNT || !amount) return;
  uint16_t z = (uint16_t)(dex - 1);
  uint16_t bi = z >> 1;
  uint8_t shift = (z & 1) ? 4 : 0;
  uint8_t old = (_research[bi] >> shift) & 0x0F;
  uint8_t now = satAdd8(old, amount, 15);
  _research[bi] = (uint8_t)((_research[bi] & ~(0x0Fu << shift)) | (now << shift));
  if (now != old) save();
}

uint8_t GameExtras::researchScore(int16_t dex) const {
  if (dex < 1 || dex > DEX_COUNT) return 0;
  uint16_t z = (uint16_t)(dex - 1), bi = z >> 1;
  uint8_t shift = (z & 1) ? 4 : 0;
  return (_research[bi] >> shift) & 0x0F;
}

uint8_t GameExtras::researchLevel(int16_t dex) const {
  uint8_t s = researchScore(dex);
  if (s >= 15) return 5;
  if (s >= 10) return 4;
  if (s >= 6) return 3;
  if (s >= 3) return 2;
  if (s >= 1) return 1;
  return 0;
}

void GameExtras::observePet(const Pet &pet) {
  int16_t d = pet.isEgg() ? 0 : pet.speciesId;
  if (d == _observedDex) return;
  _observedDex = d;
  if (d >= 1 && d <= DEX_COUNT) addResearch(d, 2); // hatch/evolution/newly migrated save
  else save();
}

void GameExtras::syncObservedPet(const Pet &pet) {
  _observedDex = pet.isEgg() ? 0 : pet.speciesId;
  prefs.putShort("xobs", _observedDex);
}
