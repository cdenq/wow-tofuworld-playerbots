/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: how the elite units (TofuElites) fight players and hunt.
// - A unit never leaves a fight for good: a hurt member breaks off (TofuTemperament::UpdateRunning), heals, and comes
//   back. A dead one is resurrected by its healer, or runs to its body, revives there, and rejoins. After a loss the unit
//   gathers and heals before it goes on ("rallied").
// - Tenacity counts the unit's deaths to an enemy group, appetite its kills in that group, both by Toll
//   (TofuEliteRules.h), per session. At the tenacity limit the dead stay down, the living fight on, and the unit then
//   goes to another zone; at both limits it leaves that group alone for the session.
// - An aggressive unit hunts in Hunting mode (TofuModes) like an assassin, together: one claimed victim, by flight master.
// The world thread decides, once a second; the map threads read what it decided.

#ifndef _PLAYERBOT_TOFUELITEFIGHTS_H
#define _PLAYERBOT_TOFUELITEFIGHTS_H

#include "ObjectGuid.h"

class Player;

namespace TofuElites
{
// World thread, every world update.
void UpdateFights(uint32 diff);

// Map threads: script hooks, for elites only.
void RecordKill(uint32 killer, uint32 killed);
void RecordDeath(uint32 guid);

// Any thread. The unit has had enough of this character for the session.
bool IsDoneWith(uint32 guid, uint32 target);

// Any thread. The dead bot stays where it is: its healer is coming, or its unit has lost.
bool KeepsLying(Player* bot);
// Any thread. The dead bot comes back by itself, so the random-bot manager leaves it alone.
bool RevivesItself(Player* bot);
// Any thread. The bot must not take a resurrection yet: the core would throw the offer away.
bool WaitsToAccept(Player* bot);

// Any thread. The unit is together and healthy, or never fought.
bool IsRallied(Player* bot);

// Any thread. The enemy the bot goes for now, or empty: its unit fights that one, or did shortly before.
ObjectGuid FoeOf(Player* bot);
}  // namespace TofuElites

#endif
