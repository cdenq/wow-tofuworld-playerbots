/*
 * Tofu Worldview: what a player lets his own bots wear, roll for, and loot (mod-tofubots-adjustments, TofuBot's Manage Auto-Behaviors window). The module sets the lookups at startup; without them, and for every other bot, stock rules hold.
 */

#ifndef PLAYERBOTS_TOFUGEARRULES_H
#define PLAYERBOTS_TOFUGEARRULES_H

#include "Define.h"

#include <functional>

class Item;
class Player;

namespace TofuGearRules
{
// Which gear in its bags a bot may put on by itself.
enum class Wear : uint8
{
    Soulbound, // bound to it or its account, or gear that never binds
    Traded,    // also gear someone handed it in a trade
    Anything,  // also unbound bind on equip gear it looted or won
};

// How a bot votes on a group loot roll. Stock: playerbots' own rules and conf keys.
enum class Roll : uint8
{
    Stock,
    Upgrades,  // Need on an upgrade, Pass on the rest
    Greedy,    // Need on an upgrade, Greed on the rest
    Unneeding, // Pass on everything
};

void SetWearLookup(std::function<Wear(Player* bot)> lookup);
void SetTradedLookup(std::function<bool(Player* bot, Item const* item)> lookup);
void SetRollLookup(std::function<Roll(Player* bot)> lookup);
void SetTakesAllLookup(std::function<bool(Player* bot)> lookup);

// The bot's rule lets it put this item on by itself. Whether the item is any better is not asked here. Any thread.
bool MayWear(Player* bot, Item const* item);

Roll RollOf(Player* bot);

// The bot is on a loot order: it takes everything the core lets it take, not only what playerbots finds useful.
bool TakesAll(Player* bot);
}  // namespace TofuGearRules

#endif
