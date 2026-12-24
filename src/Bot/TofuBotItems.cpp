/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuBotItems.h"

#include <utility>

namespace TofuBotItems
{
namespace
{
SellMarkCheck g_SellMarkCheck;
thread_local Player const* t_OrderedBot = nullptr;
}  // namespace

void SetSellMarkCheck(SellMarkCheck check) { g_SellMarkCheck = std::move(check); }

bool IsMarkedToSell(Player* bot, Item* item) { return g_SellMarkCheck && bot && item && g_SellMarkCheck(bot, item); }

OrderedEquip::OrderedEquip(Player const* bot) : previous(t_OrderedBot) { t_OrderedBot = bot; }

OrderedEquip::~OrderedEquip() { t_OrderedBot = previous; }

bool IsOrderedEquip(Player const* bot) { return bot && t_OrderedBot == bot; }
}  // namespace TofuBotItems
