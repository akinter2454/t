#!/usr/bin/env python3
"""Verify the four Digital Monster X roots against the actual C++ resolver."""
from collections import Counter
import json
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
DOC = json.loads((ROOT / "data/digimon/dmx_routes.json").read_text(encoding="utf-8"))
CPP = (ROOT / "digimon.cpp").read_text(encoding="utf-8")
PET = (ROOT / "pet.cpp").read_text(encoding="utf-8")
INO = (ROOT / "TamaPoke.ino").read_text(encoding="utf-8")
NAMES = re.findall(r'D\("([^"]+)",(\d+),(\d+),\d+,\d+\)', CPP)
ROSTER = {row["id"]: row for row in DOC["entries"]}
LEVELS = (2, 5, 12, 25, 45, 60)


def check_data():
    assert DOC["first_id"] == 458 and DOC["roots"] == [458, 563, 503, 578]
    assert DOC["editions"] == ["XA", "XB", "XC", "XD"]
    counts = {23: 30, 25: 30, 24: 44, 26: 44}
    assert Counter(row["version"] for row in ROSTER.values()) == counts
    assert sorted(ROSTER) == list(range(458, 606))
    assert len(NAMES) == 740 and NAMES[457] == ("Imperialdramon OmegaX", "22", "5")
    for version, count in counts.items():
        assert sorted(row["dex"] for row in ROSTER.values() if row["version"] == version) == list(range(1, count + 1))
    ko_table = CPP.split("static const char *const DIGI_NAMES_KO[] = {", 1)[1].split("};", 1)[0]
    ko_names = re.findall(r'"([^"]+)"', ko_table)
    assert len(ko_names) == len(NAMES)
    for index, row in ROSTER.items():
        assert NAMES[index] == (row["name"], str(row["version"]), str(row["stage"]))
        assert ko_names[index] == row["ko"]
        targets = row["normal"]
        assert len(targets) == len(set(targets)) <= 5
        assert row["level"] == (LEVELS[row["stage"]] if targets else None)
        for target in targets:
            assert target in ROSTER and ROSTER[target]["version"] == row["version"]
            assert 0 <= ROSTER[target]["stage"] - row["stage"] <= 1
            assert ROSTER[target]["name"] != "Omegamon X"
        if row.get("jogress"):
            recipe = row["jogress"]
            mate = ROSTER[recipe["partner"]]
            assert mate["jogress"]["partner"] == index
            assert mate["version"] != row["version"]
            assert ROSTER[recipe["result"]]["version"] == row["version"]
    roots = [(458, "Puttimon", "Tokomon X"), (563, "Puttimon", "Tokomon X"),
             (503, "Kiimon", "Yaamon"), (578, "Kiimon", "Yaamon")]
    normal_reachable = set()
    for source, baby, child in roots:
        assert ROSTER[source]["name"] == baby
        assert ROSTER[ROSTER[source]["normal"][0]]["name"] == child
        reachable = {source}
        while True:
            expanded = reachable | {t for i in reachable for t in ROSTER[i]["normal"]}
            if expanded == reachable:
                break
            reachable = expanded
        assert reachable == {i for i, r in ROSTER.items()
                             if r["version"] == ROSTER[source]["version"] and r["name"] != "Omegamon X"}
        normal_reachable.update(reachable)
    fusion_reachable = {row["jogress"]["result"] for i, row in ROSTER.items()
                        if i in normal_reachable and row.get("jogress") and row["jogress"]["partner"] in normal_reachable}
    assert normal_reachable | fusion_reachable == ROSTER.keys()
    assert "digimonVersionFromSlot(digimonMenuSlot(slot))" in INO
    assert "pet.setDigimonVersion(" in INO and "petDigimonEggSpecies(version)" in PET
    assert "digimonDmxBranchCount(id)" in INO and "digimonDmxJogressPartner(id)" in INO
    assert (ROOT / "TamaPoke.ino").read_bytes() == (ROOT / "firmware_source/TamaPoke.ino").read_bytes()
    assert re.search(r"#define\s+SAVE_VERSION\s+2\b", (ROOT / "save.h").read_text())
    expansion=json.loads((ROOT / "data/digimon/rom_expansion.json").read_text(encoding="utf-8"))
    entries={r["id"]:r for r in expansion["entries"]}
    assert sorted(entries)==list(range(606,740))
    for i,row in entries.items():
        assert NAMES[i]==(row["name"],str(row["version"]),str(row["stage"]))
        assert ko_names[i]==row["ko"]
        assert len(row["frame_map"])==15 and all(0<=f<len(row["frames"]) for f in row["frame_map"])
        assert all(entries[t]["version"]==row["version"] and entries[t]["stage"]>=row["stage"] for t in row["targets"])
    for g in expansion["groups"]:
        reachable={g["root"]}
        for _ in range(10):
            reachable |= {t for i in reachable for t in entries[i]["targets"]}
        assert reachable==set(range(g["first"],g["first"]+g["count"]))



def branch_cases():
    cases = []
    for i, row in ROSTER.items():
        targets = row["normal"]
        level = row["level"]
        if not targets:
            cases.append((i, 100, [0, 0, 0, 0], i))
            continue
        for stat in range(4):
            train = [0, 0, 0, 0]
            train[stat] = 6
            destination = targets[stat % min(4, len(targets))]
            cases.extend([(i, level - 1, train, i), (i, level, train, destination),
                          (i, 100, train, destination)])
        if len(targets) > 4:
            cases.append((i, level, [4, 4, 4, 4], targets[4]))
    expansion = json.loads((ROOT / "data/digimon/rom_expansion.json").read_text(encoding="utf-8"))
    for row in expansion["entries"]:
        i, targets = row["id"], row["targets"]
        if not targets:
            cases.append((i,100,[0,0,0,0],i)); continue
        level = LEVELS[row["stage"]]
        for stat in range(4):
            for amount in (6,9):
                train=[0,0,0,0]; train[stat]=amount
                target=targets[stat+(4 if amount>=8 else 0)] if len(targets)==8 else targets[stat%len(targets)]
                cases.extend([(i,level-1,train,i),(i,level,train,target),(i,100,train,target)])
    return cases


def compile_check():
    cases = branch_cases()
    table = "\n".join(
        "  {%d, %d, {%d,%d,%d,%d}, %d}," % (source, level, *training, target)
        for source, level, training, target in cases
    )
    egg_start = PET.index("static uint16_t petDigimonEggSpecies(")
    egg_function = PET[egg_start:PET.index("\n}", egg_start) + 2]
    arduino = '''#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
using std::min;
using std::max;
#define PROGMEM
inline unsigned long millis() { return 0; }
inline long random(long) { return 0; }
inline long random(long lo, long) { return lo; }
'''
    preferences = '''#pragma once
#include <cstddef>
#include <cstdint>
class Preferences {
public:
    void begin(const char*, bool) {}
    void end() {}
    bool getBool(const char*, bool fallback = false) { return fallback; }
    uint8_t getUChar(const char*, uint8_t fallback = 0) { return fallback; }
    uint16_t getUShort(const char*, uint16_t fallback = 0) { return fallback; }
    uint32_t getUInt(const char*, uint32_t fallback = 0) { return fallback; }
    size_t getBytesLength(const char*) { return 0; }
    size_t getBytes(const char*, void*, size_t) { return 0; }
    void putBool(const char*, bool) {}
    void putUChar(const char*, uint8_t) {}
    void putUShort(const char*, uint16_t) {}
    void putUInt(const char*, uint32_t) {}
    void putBytes(const char*, const void*, size_t) {}
};
'''
    harness = '''#include <cassert>
#include <cstdio>
#include "digimon.h"
#include "egg_themes.h"

''' + egg_function + '''

struct EvolutionCase { uint16_t source; uint8_t level; uint8_t training[4]; uint16_t target; };
static constexpr EvolutionCase CASES[] = {
''' + table + '''
};
int main() {
    assert(DIGI_SPECIES_COUNT == 740 && DIGI_DEVICE_SLOT_COUNT == 26);
    assert(eggThemeForSource(11 + 18, 11, 10) == 29);
    assert(eggThemeForSource(11 + 19, 11, 10) == 30);
    assert(eggThemeForSource(11 + 20, 11, 10) == 31);
    assert(eggThemeForSource(11 + 21, 11, 10) == 32);
    for (uint8_t slot = 0; slot < DIGI_DEVICE_SLOT_COUNT; ++slot) {
        uint8_t version = digimonVersionFromSlot(slot);
        assert(isDigimonDeviceVersion(version));
        assert(digimonSlotFromVersion(version) == slot);
        assert(digimonMenuSlot(digimonMenuSlot(slot)) == slot);
    }
    assert(!isDigimonDeviceVersion(31) && digimonVersionFromSlot(26) == 1);
    assert(digimonVersionFromSlot(18) == DMX_XA && digimonVersionFromSlot(19) == DMX_XC);
    const uint8_t versions[4] = {DMX_XA, DMX_XB, DMX_XC, DMX_XD};
    const uint16_t roots[4] = {458, 563, 503, 578};
    for (uint8_t i = 0; i < 4; ++i) {
        uint8_t slot = digimonMenuSlot(18 + i);
        assert(digimonVersionFromSlot(slot) == versions[i]);
        assert(petDigimonEggSpecies(versions[i]) == roots[i]);
        assert(digimonDmxEdition(versions[i]) == 'A' + i && digimonDmxDexNumber(roots[i]) == 1);
        for (uint8_t other = 0; other < i; ++other) {
            assert(eggThemeSprite(29 + i,0).px != eggThemeSprite(29 + other,0).px);
        }
    }
    const uint16_t expansionRoots[4]={606,637,668,702};
    for(unsigned n=0;n<4;n++){
        assert(digimonVersionFromSlot(22+n)==27+n);
        assert(petDigimonEggSpecies(27+n)==expansionRoots[n]);
        assert(eggThemeForSource(11+22+n,11,10)==33+n);
    }
    for(unsigned i=606;i<740;i++){
        assert(digimonDmxBranchCount(i)==0 && digimonDmxDexNumber(i)==0);
        assert(!digimonHasJogressPotential(i) && !isDigiFusionSpecies(i));
        assert(digimonJogressTarget(i,100,100,100,100,100,nullptr)==DIGI_NO_FUSION);
        assert(digimonIndex(makeDigimonId(i))==i);
    }
    assert(makeDigimonId(458) == 2458 && digimonIndex(makeDigimonId(605)) == 605);
    for (const EvolutionCase& c : CASES) {
        uint16_t actual = digimonEvolutionTarget(c.source, c.level, c.training[0], c.training[1],
                                                 c.training[2], c.training[3], nullptr);
        if (actual != c.target) {
            std::fprintf(stderr, "DMX id %u at level %u: expected %u, got %u\\n", c.source, c.level, c.target, actual);
            return 1;
        }
    }
    uint8_t best[DIGI_SPECIES_CAP] = {};
    uint8_t materials[(DIGI_SPECIES_CAP + 7)/8] = {};
    const uint16_t results[2] = {497, 574};
    const uint16_t parents[2] = {485, 494};
    for (uint8_t i = 0; i < 2; ++i) {
        const uint16_t active = parents[i], mate = parents[1-i];
        const uint16_t result = results[i];
        assert(digimonHasJogressPotential(active) && !digimonHasNormalEvolutionPotential(active));
        assert(digimonJogressLevel(active) == 55 && digimonDmxJogressPartner(active) == mate);
        assert(digimonJogressTarget(active, 100, 0, 0, 0, 0, best) == DIGI_NO_FUSION);
        best[mate] = 54;
        assert(digimonJogressTarget(active, 55, 0, 0, 0, 0, best) == DIGI_NO_FUSION);
        best[mate] = 55;
        assert(digimonJogressTarget(active, 54, 0, 0, 0, 0, best) == DIGI_NO_FUSION);
        assert(digimonJogressTarget(active, 55, 0, 0, 0, 0, best) == result);
        materials[mate >> 3] = 1u << (mate & 7);
        assert(digimonJogressTarget(active, 55, 0, 0, 0, 0, nullptr, materials) == result);
        assert(isDigiFusionSpecies(result) && !digimonHasEvolutionPotential(result));
        assert(DIGI_SPECIES[result].version == DIGI_SPECIES[active].version);
        best[mate] = 0;
    }
    assert(digimonEvolutionTarget(4, 25, 0, 1, 9, 0, best) == 11);
    assert(digimonEvolutionTarget(11, 45, 9, 0, 0, 0, best) == 14);
    best[32] = 55;
    assert(digimonJogressTarget(14, 55, 0, 0, 0, 0, best) == DIGI_OMNIMON_ALTER_S);
    std::printf("DMX + ROM expansion firmware checks: %zu branch/gate cases, four egg slots, both directions of Jogress.\\n",
                sizeof(CASES)/sizeof(CASES[0]));
}
'''
    with TemporaryDirectory(prefix="tamapoke-dmx-") as name:
        temp = Path(name)
        (temp / "Arduino.h").write_text(arduino)
        (temp / "Preferences.h").write_text(preferences)
        (temp / "check.cpp").write_text(harness, encoding="utf-8")
        program = temp / "check"
        subprocess.run(
            ["g++", "-std=c++11", "-O1", "-ffunction-sections", "-fdata-sections",
             "-fsanitize=undefined", "-fno-sanitize-recover=all",
             "-I" + str(temp), "-I" + str(ROOT), str(ROOT / "digimon.cpp"),
             str(temp / "check.cpp"), "-Wl,--gc-sections", "-o", str(program)],
            check=True,
        )
        subprocess.run([str(program)], check=True)


if __name__ == "__main__":
    check_data()
    compile_check()
