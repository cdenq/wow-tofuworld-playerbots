/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: the rules of the fixed random-bot population as plain functions (no core types, no database), used by
// TofuPopulation: who gets which role and level bracket, when a bot restarts its bracket, and who logs in next.

#ifndef _PLAYERBOT_TOFUPOPULATIONRULES_H
#define _PLAYERBOT_TOFUPOPULATIONRULES_H

#include "Define.h"

#include <array>
#include <random>
#include <vector>

namespace TofuPopulation
{
constexpr uint32 TOP_LEVEL = 80;
constexpr uint32 DEATH_KNIGHT_MIN_LEVEL = 56;  // below it playerbots sees a death knight as not started

// Stored in playerbots_tofu_population.role: never renumber.
enum class Role : uint8
{
    NORMAL = 0,
    GANKER = 1,
    ASSASSIN = 2,
    ROLEPLAYER = 3,
    ELITE = 4,       // level 80 for good
    ADVENTURER = 5,  // level 80 for good, in an ordinary guild
};
constexpr uint32 ROLE_COUNT = 6;

struct Shares
{
    uint32 bracketSize = 5;
    uint32 level80Pct = 20;     // of all bots
    uint32 gankerPct = 25;      // of the levelers, assassins included
    uint32 assassinPct = 25;    // of the gankers
    uint32 roleplayerPct = 0;   // of the levelers
    uint32 elitePct = 90;       // of the level 80 share
    uint32 perFaction = 0;      // places per faction, every one with a twin in the other faction; 0: all bots, no twins
};

// The slots of a role and bracket count from 0 in each faction. Twins: same role, bracket, and slot.
constexpr uint32 NO_SLOT = 65535;

struct Place
{
    Role role = Role::NORMAL;
    uint8 low = 0;
    uint8 high = 0;  // low = high = 80 for the level 80 share

    bool operator==(Place const&) const = default;
};

struct Candidate
{
    uint32 guid = 0;
    uint8 team = 0;  // 0 or 1
    uint8 level = 1;
    uint8 playerClass = 0;
    bool deathKnight = false;
    bool leadsOrdinaryGuild = false;  // never gets a role with its own guild
    bool hasPlace = false;            // `place` is the stored one
    bool hasRoleHint = false;         // no stored place, but in a role guild (`roleHint`)
    Role roleHint = Role::NORMAL;
    Place place;
    uint32 slot = NO_SLOT;  // in: the stored one; out: the new one
    bool assigned = false;  // out: `place` is the new one
};

// The bottom level of every bracket, lowest first; the last bracket ends at 80.
std::vector<uint8> BracketLows(uint32 bracketSize);

// Gives every candidate a place, per team: the shares, each role spread evenly over the brackets. Stored places that
// still fit are kept, then role guild members keep their role, then as many bots as possible stay at their level.
// With `perFaction` both teams get the same places (as many as the smaller team can fill), bots that had a place go before those that had none, elite twins have the same class, and the bots left over stay without a place.
void Assign(std::vector<Candidate>& candidates, Shares const& shares, std::mt19937& rng);

using LevelCounts = std::array<uint32, TOP_LEVEL + 1>;

// The level a bot that just logged in restarts at, or 0 to go on. `counts`: how many bots of the same bracket are at
// each level, this one included. `topPlayed`: seconds played at 80 in the top leveling bracket.
uint32 RestartLevel(uint32 level, Place const& place, bool deathKnight, LevelCounts const& counts, uint32 topPlayed,
                    uint32 topStay);

struct RosterEntry
{
    uint32 guid = 0;
    uint8 team = 0;
    Place place;
    uint32 slot = NO_SLOT;
    uint32 unit = 0;  // bots with the same number log in together (TofuElites); 0: alone
    bool inSet = false;
    uint32 lastOnline = 0;
};

// Up to `count` bots outside the set to log in: always from the role, bracket, and team furthest below its online
// share, the one offline longest first. The bots of a unit are picked together, next to each other, also when that is one or two more than `count`. With `twins` both twins are picked together, next to each other, and only while both are outside the set.
std::vector<uint32> PickNext(std::vector<RosterEntry> roster, uint32 onlinePct, uint32 count, bool twins,
                             std::mt19937& rng);

// The same number for both twins in the same run of their bracket: their gear tier comes from it.
uint32 TwinHash(Place const& place, uint32 slot, uint32 run);
}  // namespace TofuPopulation

#endif
