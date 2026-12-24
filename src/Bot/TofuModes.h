/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: what a random bot of the fixed population (TofuPopulation) spends its time on: World (leveling in the
// zones of its level), City (a stay in a city), or Hunting (gankers and assassins; mod-autonomous-altbots runs the
// hunt). A bot draws how long it stays in a mode; then the next one is picked so that time follows the shares of its
// role. Adventurers have no modes. Conf: Playerbots.TofuModes.*, read once at startup.

#ifndef _PLAYERBOT_TOFUMODES_H
#define _PLAYERBOT_TOFUMODES_H

#include "TofuTemperamentRules.h"

#include <string>

class Player;

namespace TofuModes
{
// After TofuPopulation::Load.
void Load();

// Off without the fixed population.
bool Enabled();

// Any thread. True for a random bot that has modes: enabled, and not an adventurer.
bool Governs(Player* bot);
bool IsInCity(Player* bot);

// Any thread. True while the bot is in Hunting mode; the module starts and keeps a hunt only then.
bool MayHunt(uint32 guid);

// Everything below runs on the world thread only.

// The bot logged in.
void OnLogin(uint32 guid);

// The module: a hunt began.
void OnHuntStarted(uint32 guid);

// The module: the hunt is over, or none could begin; then the bot does not try again for a while. Its next mode is
// picked at its next update.
void OnHuntEnded(uint32 guid);

// Any thread. The bot was moved to a zone of its level after a death: it is in World from now on.
void SendToWorld(uint32 guid);

// One update of an online bot: its clock, and the mode it has to enter now, or NONE. `ready`: it can be moved.
Mode Update(Player* bot, bool ready);

// The bot entered the mode Update returned.
void Entered(uint32 guid, Mode mode);

Mode Current(uint32 guid);

// Every 30 minutes: the share of time each role spent in each mode since the last line.
void LogStatus();

// "World, 34 minute(s) left", or "" without modes.
std::string Describe(uint32 guid);
}  // namespace TofuModes

#endif
