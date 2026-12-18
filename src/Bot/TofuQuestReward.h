/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: how every bot picks a quest reward choice, shared by the new rpg turn-in (NewRpgBaseAction) and the
// quest strategy turn-in (TalkToQuestGiverAction).

#ifndef _PLAYERBOT_TOFUQUESTREWARD_H
#define _PLAYERBOT_TOFUQUESTREWARD_H

#include "Define.h"

class Player;
class PlayerbotAI;
class Quest;
struct ItemTemplate;

namespace TofuQuestReward
{
// How much wearing the item would raise the bot's stat score (StatsWeightCalculator: its class, talent spec, and role)
// over what it wears in the slot the item would take. Any armor type the bot can use counts, so a Retribution paladin
// weighs leather or mail against plate. Rings and trinkets replace the weaker of their two slots, a one-hander of a
// dual wielder the weaker hand, a two-hander the main hand and the off-hand together, and an off-hand item next to a
// worn two-hander the two-hander. 0 when the bot cannot use or wear the item (level, proficiency, the core's equip
// checks and every OnPlayerCanEquipItem hook, so challenge-mode and multibox binding rules apply) or it is no gain.
float UpgradeGain(Player* bot, PlayerbotAI* botAI, ItemTemplate const* proto);

// The reward choice index to take: the biggest UpgradeGain, else the choice that sells for most (sell price times
// count; for a bot running a dailies strategy, plus the average gold inside, MinMoneyLoot and MaxMoneyLoot, so it takes
// Champion's Purse over Champion's Writ). upgrade is set when the pick raises the bot's stat score, so the caller
// equips it after the turn-in.
uint32 Pick(Player* bot, PlayerbotAI* botAI, Quest const* quest, bool& upgrade);

// After a turn-in that took an upgrade: put the item on now, even below Playerbots.EquipUpgradeThreshold.
void EquipPicked(PlayerbotAI* botAI, Quest const* quest, uint32 choice);
}  // namespace TofuQuestReward

#endif
