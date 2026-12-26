/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: the fixed random-bot population. Every random-bot character has a permanent role (its guild) and a
// permanent level bracket, kept in acore_playerbots.playerbots_tofu_population. It levels only inside the bracket,
// starts the bracket over when it is done, and logs in and out in sessions. The rules are in TofuPopulationRules.h.

#ifndef _PLAYERBOT_TOFUPOPULATION_H
#define _PLAYERBOT_TOFUPOPULATION_H

#include "TofuPopulationRules.h"

#include <string>
#include <unordered_set>
#include <vector>

class Player;

namespace TofuPopulation
{
// Reads Playerbots.TofuPopulation.* once, at startup (PlayerbotAIConfig::Initialize).
void Load();

bool Enabled();

// Any thread. 0 for a character without a place, and while disabled.
uint32 BracketTop(uint32 guid);
uint32 GearTier(uint32 guid);

// Any thread. True for a guild whose members are set by role: the ganker guilds, the roleplayer guild, the elite guild.
bool IsRoleGuild(uint32 guildId);

// True for a bot whose role has a guild of its own, also before it is in it: ordinary guild assignment skips it.
bool HasRoleGuild(uint32 guid);

// The role guild names are not for ordinary bot guilds.
bool IsRoleGuildName(std::string const& name);

// The most XP the bot may still get: up to the top of its bracket. `amount` when it has no place.
uint32 LimitXP(Player* bot, uint32 amount);

// Everything below runs on the world thread only (RandomPlayerbotMgr).

// Once: loads the stored places and gives every character of the random-bot accounts one.
void Prepare(std::vector<uint32> const& accounts);

// How many bots are online at a time.
uint32 OnlineTarget();

// Runs the clocks of the bots in the set, and moves bots into their role guilds. Returns the bots of the set whose
// session is over and those without a place.
std::vector<uint32> Update(std::unordered_set<uint32> const& botSet);

// The next `count` bots to log in; their sessions start. `filled`: false while the set fills after a server start.
std::vector<uint32> Pick(std::unordered_set<uint32> const& botSet, uint32 count, bool filled);

// The bot left the set.
void OnSessionEnd(uint32 guid);

// The bot, its twin, and its unit log out as soon as they may; others take their places.
void EndSession(uint32 guid);

// True until the bot's first update after a login.
bool ChecksRestart(uint32 guid);

bool HasRole(uint32 guid, Role role);

// At the bot's first update after a login: the level it restarts its bracket at, or 0. A restart rolls a new gear tier.
uint32 TakeRestart(Player* bot);
}  // namespace TofuPopulation

#endif
