/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: the elites of the fixed random-bot population (TofuPopulation, role ELITE). Every elite is level 80 and
// belongs to a unit of one, two, or three, formed once and kept in acore_playerbots.playerbots_tofu_elites with the
// unit's character: whether it starts fights (always only with its exact level: Parity), its tenacity, and its appetite.
// A unit logs in and out together (TofuPopulation::Pick), and plays as a party: one bot leads and keeps its own plans,
// the others follow it. The rules are in TofuEliteRules.h. Conf: Playerbots.TofuElites.*, read once at startup.

#ifndef _PLAYERBOT_TOFUELITES_H
#define _PLAYERBOT_TOFUELITES_H

#include "TofuEliteRules.h"
#include "TofuTemperamentRules.h"

#include <map>
#include <string>
#include <vector>

class Player;

namespace TofuElites
{
struct Traits
{
    bool aggressive = false;
    TofuTemperament::Tenacity tenacity = TofuTemperament::Tenacity::STEADY;
    uint32 appetite = 2;
};

void Load();

// World thread, once, from TofuPopulation::Prepare: `members` are all elites, without their units. `canLogInTogether` is
// false while the population has twins: then everyone is a solo.
void Prepare(std::vector<Member> members, bool canLogInTogether);

// Any thread. 0 for a bot that is no elite.
uint32 UnitOf(uint32 guid);
bool IsElite(uint32 guid);
bool GetTraits(uint32 guid, Traits& out);

// Any thread. The bot is in a group that one of its own unit leads.
bool InUnitGroup(Player* bot);

// Any thread. An elite joins no player's group but a GM's (and the core refuses an invite to a duo or trio, which is a
// party already).
bool RefusesInvite(Player* bot, Player* inviter);

// Any thread. The talent template of its job, or -1.
int32 SpecTemplate(Player* bot);

// World thread. True once after its unit was formed: the bot has to start over in the spec of its job.
bool NeedsNewSpec(uint32 guid);
void GotNewSpec(uint32 guid);

// Any thread. The gear tier (TofuGearTiers, 6 to 9) of an elite, or 0.
uint32 GearTier(uint32 guid);

// World thread. True until the bot was geared at its tier once.
bool NeedsGear(uint32 guid);
void GotGear(uint32 guid);

// Any thread. The first member of the bot's unit, which stands for all of it in claims and hunts; the bot itself when it is no
// elite.
uint32 LeadOf(uint32 guid);

// World thread. Unit -> members, the one that leads first.
std::map<uint32, std::vector<uint32>> const& Units();
// World thread. The member's job.
Job JobOf(uint32 guid);

// World thread, every update of the random-bot manager: groups the units, and brings back who fell behind.
void Update();

// "trio, healer, with Name and Name", or "" for a bot that is no elite.
std::string Describe(uint32 guid);
}  // namespace TofuElites

#endif
