/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: visits. Very rarely a normal random bot of the fixed population rides up to a character a human plays,
// for one event: a class buff with a story, or a death roll for gold. The character rolls for a visit, not the bot: once
// a minute while it is online and not AFK, with a chance of 1 in (HoursPerVisit x 60), so the number of bots or players
// does not matter. A visit that is due waits until the character is outdoors in the open world. The visitor must belong
// in the zone. While a visit lasts the bot's own AI is off and this file moves it; it all runs on the world thread, after
// the maps were updated. Conf: Playerbots.TofuSeek.*, read once at startup.

#ifndef _PLAYERBOT_TOFUSEEK_H
#define _PLAYERBOT_TOFUSEEK_H

#include "Define.h"

#include <string>

class Player;
class WorldPacket;
class WorldSession;

namespace TofuSeek
{
// After TofuPopulation::Load.
void Load();

// Any thread. The bot is on a visit: its AI, its mode, its session, and the random-bot manager leave it alone. Other
// modules let its trades through.
bool IsSeeking(Player* bot);

// World thread, every world update.
void Update(uint32 diff);

// Any thread: script hooks. What a visited character says or whispers, and what it rolls with /roll.
void OnPacketReceived(WorldSession* session, WorldPacket const& packet);
void OnPacketSent(WorldSession* session, WorldPacket const& packet);

// World thread. A visit now, for a test: `event` is "buffer", "roller", or empty for either. Returns what happens.
std::string Force(Player* player, std::string const& event);
}  // namespace TofuSeek

#endif
