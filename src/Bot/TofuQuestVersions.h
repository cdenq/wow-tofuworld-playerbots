/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: listed class and faction versions of a quest (for example Among the Champions: an Alliance and a
// Horde copy, each for death knights and for every other class). A bot that cannot take the master's copy for its class
// or race uses its own copy of the same set: mod-autonomous-altbots' multibox accept, turn-in, and abandon, and
// mod-tofubots-adjustments' qnpc, qsync, and quest tally. The sets come from AutonomousAltBots.Multibox.QuestVersions
// (SetSets at config load); with none set, nothing here finds a version.

#ifndef _PLAYERBOT_TOFUQUESTVERSIONS_H
#define _PLAYERBOT_TOFUQUESTVERSIONS_H

#include <string>
#include <vector>

#include "Define.h"

class Object;
class Player;
class Quest;

namespace TofuQuestVersions
{
// Replaces every set (each a list of quest IDs). Quest IDs with no template, and sets left with fewer than two quests,
// are dropped. Any thread; the multibox module calls it at config load.
void SetSets(std::vector<std::vector<uint32>> const& sets);

// Number of sets in use.
uint32 SetCount();

// Every listed quest ID (all sets).
std::vector<uint32> AllListed();

// The other quests of the quest's set (empty when the quest is not listed).
std::vector<uint32> Others(uint32 questId);

// True when the bot fails the quest's class or race (SatisfyQuestClass, SatisfyQuestRace).
bool ClassOrRaceBlocks(Player* bot, Quest const* quest);

// The bot's own copy of a quest it cannot take for class or race: of the set's other quests whose class and race the
// bot meets, the one in its quest log, else one it turned in, else one it can take now, else the first. nullptr when
// the bot meets the quest's own class and race, or the quest is not listed, or no copy fits it.
Quest const* Mine(Player* bot, Quest const* quest);

// The bot's own copy that it holds in its quest log (as Mine), else nullptr.
Quest const* Held(Player* bot, Quest const* quest);

// The bot's own copy that it can take now (CanTakeQuest and CanAddQuest), else nullptr.
Quest const* ForTake(Player* bot, Quest const* quest);

// The master holds or turned in this quest or another quest of its set.
bool MasterHasAny(Player* master, uint32 questId);

// A loaded creature or object on the bot's map, any distance, that starts (forReward false) or ends (true) the quest:
// the copy's own quest giver, used as if it stood next to the bot. nullptr when none is loaded on its map.
Object* FindGiver(Player* bot, Quest const* quest, bool forReward);

// "death knight version", "Horde version", "Horde death knight version", or "version": what the bot's copy is,
// compared with the master's copy.
std::string Label(Quest const* masterQuest, Quest const* mine);

// The name of a quest giver for chat ("" for none).
std::string GiverName(Object const* giver);
}  // namespace TofuQuestVersions

#endif
