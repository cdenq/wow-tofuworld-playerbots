/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: what a player decided about single items of his bots, shared between modules. Set by mod-tofubots-adjustments (its bot inventory window), read by mod-autonomous-altbots. Kept out of TofuAutonomousAlt.h, which many files include.

#ifndef _PLAYERBOT_TOFUBOTITEMS_H
#define _PLAYERBOT_TOFUBOTITEMS_H

#include <functional>

class Item;
class Player;

namespace TofuBotItems
{
// Sell marks: the player marked this very stack for sale. The multibox sale sells it whatever its usage, and the guild bank deposit leaves it in the bags. With no check set, nothing is marked. Set once at startup.
using SellMarkCheck = std::function<bool(Player* bot, Item* item)>;
void SetSellMarkCheck(SellMarkCheck check);
bool IsMarkedToSell(Player* bot, Item* item);

// While one of these lives, the bot is putting on an item its player chose by hand, so rules about what bots put on by themselves (unbound bind on equip gear stays in the bags) do not apply. Same thread only.
class OrderedEquip
{
public:
    explicit OrderedEquip(Player const* bot);
    ~OrderedEquip();
    OrderedEquip(OrderedEquip const&) = delete;
    OrderedEquip& operator=(OrderedEquip const&) = delete;

private:
    Player const* previous;
};
bool IsOrderedEquip(Player const* bot);
}  // namespace TofuBotItems

#endif
