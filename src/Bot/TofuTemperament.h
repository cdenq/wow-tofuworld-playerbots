/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: the temperament of the random bots of the fixed population (TofuPopulation), rolled at every login
// (an elite's comes from its unit instead and never changes, TofuElites):
// - disposition: whom it starts a fight with or runs from, by level, and whether it is PvP-flagged;
// - nerve: whether it runs at low health against a player;
// - tenacity: whether it comes back, goes to another zone, or logs out after a death;
// - appetite: how often it kills the same character before it leaves it alone for the session.
// A level cap stands over every disposition, and also holds for autonomous alts: no fight is started with a character
// LevelCap or more levels below the bot. Self-defense, duels, battlegrounds, and a battle for Wintergrasp are free.
// The rules are in TofuTemperamentRules.h. Conf: Playerbots.TofuTemperament.*, read once at startup.

#ifndef _PLAYERBOT_TOFUTEMPERAMENT_H
#define _PLAYERBOT_TOFUTEMPERAMENT_H

#include "ObjectGuid.h"
#include "TofuTemperamentRules.h"

#include <string>
#include <vector>

class Player;

namespace TofuTemperament
{
// After TofuPopulation::Load.
void Load();

// Off without the fixed population.
bool Enabled();
uint32 LevelCap();

// Any thread. True for a random bot with a temperament (rolled at login) that no player leads.
bool Applies(Player* bot);

// Any thread. Whether the bot fights this character at all: guild, level cap, and, when Applies(bot), disposition, the
// Hardcore rule, and appetite. True while disabled.
bool IsPrey(Player* bot, Player* target);

// A Hardcore character: a player's or an autonomous alt.
bool IsHardcore(Player* player);

// Any thread. IsPrey, and the kill cooldown is over. The caller handles self-defense and the flag. True while disabled.
bool MayStartFight(Player* bot, Player* target);

// Any thread. The bot has killed this character as often as its appetite wants.
bool HasHadEnough(Player* bot, ObjectGuid target);

// Map thread of the bot, from the trigger "tofu run": keeps track of whether the bot is running, and starts or stops.
bool UpdateRunning(Player* bot);

// Map thread of the bot: a passive or defensive bot says so when an enemy player's character comes near.
bool GreetNearbyPlayer(Player* bot);

// Map thread of the bot: the nearest enemy character it sees, flagged or a player's, or nullptr.
Player* NearestEnemy(Player* bot, float range);

// Map threads: script hooks.
void OnKill(Player* killer, Player* killed);
void OnKilledByCreature(Player* killed);
void OnDied(Player* player);

// World thread: at a random bot's login.
void Roll(Player* bot);

// World thread: the PvP flag of the disposition, set again whenever the core or playerbots dropped it. False when the
// bot has no temperament.
bool ApplyPvPFlag(Player* bot);

struct Death
{
    uint32 guid = 0;
    AfterDeath outcome = AfterDeath::CONTINUE;
    uint32 zoneId = 0;
    uint32 time = 0;  // unix time
};

// The lowest level that belongs in the zone (Playerbots.ZoneBracket.*), or 0 when the zone has no bracket.
uint32 ZoneLowestLevel(uint32 zoneId);

// World thread: the deaths since the last call that need something done (not CONTINUE).
std::vector<Death> TakeDeaths();

// World thread: the bot goes to another zone than this one of its level, as after a death it has had enough of.
void Leave(uint32 guid, uint32 zoneId);

// World thread, from RandomPlayerbotMgr::Revive: true once after a death with the outcome CONTINUE, so the bot is not
// teleported away.
bool TakeRevivesHere(uint32 guid);

// "honorable, calculating, steady, appetite 3", or "" without a temperament.
std::string Describe(uint32 guid);
}  // namespace TofuTemperament

#endif
