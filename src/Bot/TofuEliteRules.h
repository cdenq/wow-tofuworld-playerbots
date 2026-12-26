/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: the rules of the elite units as plain functions (no core types, no database), used by TofuElites, so
// they compile and run alone with a stub Define.h.

#ifndef _PLAYERBOT_TOFUELITERULES_H
#define _PLAYERBOT_TOFUELITERULES_H

#include "Define.h"

#include <random>
#include <vector>

namespace TofuElites
{
// Stored in playerbots_tofu_elites.job: never renumber.
enum class Job : uint8
{
    ANY = 0,  // a solo keeps whatever spec it has
    HEALER = 1,
    MELEE = 2,
    RANGED = 3,
};

struct Member
{
    uint32 guid = 0;
    uint8 team = 0;  // 0 or 1
    uint8 playerClass = 0;
    uint32 unit = 0;  // in: the stored unit, 0 for none; out: its unit
    Job job = Job::ANY;
    bool isNew = false;  // out: the unit was formed now
};

struct UnitShares
{
    uint32 duoPct = 25;   // of the units
    uint32 trioPct = 25;  // the rest are solos
};

bool CanDo(uint8 playerClass, Job job);

// The talent template (Playerbots.PremadeSpecName.<class>.<n>) for the job, or -1 to roll one as usual.
int32 SpecFor(uint8 playerClass, Job job);

// Gives every elite a unit. Stored units whose members are all still elites of one team are kept (`sizes`: how many members
// each stored unit had). The others are formed anew, per team: trios are a healer, a melee, and a ranged; duos a healer and
// a damage dealer; everyone left is a solo. A duo or trio that cannot be filled becomes solos.
void FormUnits(std::vector<Member>& members, std::vector<std::pair<uint32, uint32>> const& sizes, UnitShares const& shares,
               std::mt19937& rng);

// What `counts` (deaths per member of a unit, or kills per member of an enemy group) add up to against a limit of
// tenacity or appetite: the larger of the mean and half the highest. A trio killed once each is 1; one member killed 5
// times and the others never is 2.5.
double Toll(std::vector<uint32> const& counts);

// The deaths, by Toll, after which a unit has lost. `tenacity`: 0 stubborn, 1 steady, 2 flighty.
double TenacityLimit(uint32 tenacity);

// The gear tier of a new elite: 7 to 9 for a solo, 6 to 8 for a member of a duo or trio.
uint32 RollGearTier(bool isSolo, std::mt19937& rng);
}  // namespace TofuElites

#endif
