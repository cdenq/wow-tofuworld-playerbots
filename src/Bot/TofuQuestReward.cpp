/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: quest reward choice for every bot (see TofuQuestReward.h).

#include "TofuQuestReward.h"

#include <algorithm>
#include <string>

#include "ChatHelper.h"
#include "EquipAction.h"
#include "Item.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "QuestDef.h"
#include "RandomPlayerbotMgr.h"
#include "StatsWeightCalculator.h"
#include "TofuAutonomousAlt.h"

namespace TofuQuestReward
{
namespace
{
bool IsTitanGripWeapon(ItemTemplate const* proto)
{
    return proto->InventoryType == INVTYPE_2HWEAPON &&
           (proto->SubClass == ITEM_SUBCLASS_WEAPON_AXE2 || proto->SubClass == ITEM_SUBCLASS_WEAPON_MACE2 ||
            proto->SubClass == ITEM_SUBCLASS_WEAPON_SWORD2);
}

// Two-hander in the main hand that the bot cannot pair with an off-hand item.
bool WearsBlockingTwoHander(Player* bot, Item const* mainHand)
{
    if (!mainHand || mainHand->GetTemplate()->InventoryType != INVTYPE_2HWEAPON)
        return false;
    return !(bot->CanTitanGrip() && IsTitanGripWeapon(mainHand->GetTemplate()));
}

// The same weights the stock gear check uses (ItemUsageValue), with the spec's preferred weapons counted per slot.
float ScoreWorn(StatsWeightCalculator& calculator, Item const* item, uint8 slot)
{
    if (!item)
        return 0.0f;
    return calculator.CalculateItem(item->GetEntry(), item->GetItemRandomPropertyId(), slot);
}

bool CanWear(Player* bot, PlayerbotAI* botAI, ItemTemplate const* proto)
{
    if (bot->CanUseItem(proto) != EQUIP_ERR_OK)
        return false;

    Item* test = Item::CreateItem(proto->ItemId, 1, bot);
    if (!test)
        return false;
    uint16 dest = 0;
    bool const wearable = botAI->CanEquipItem(NULL_SLOT, dest, test, true, true) == EQUIP_ERR_OK;
    test->RemoveFromUpdateQueueOf(bot);
    delete test;
    return wearable;
}

// A bot running the dailies (any combat strategy named "dailies ...": mod-tofubots-adjustments' dailies assist,
// dailies frost, dailies unholy).
bool RunsDailies(PlayerbotAI* botAI)
{
    if (!botAI)
        return false;
    for (std::string const& name : botAI->GetStrategies(BOT_STATE_COMBAT))
        if (name.rfind("dailies ", 0) == 0)
            return true;
    return false;
}
}  // namespace

float UpgradeGain(Player* bot, PlayerbotAI* botAI, ItemTemplate const* proto)
{
    if (!bot || !botAI || !proto)
        return 0.0f;
    if (proto->Class != ITEM_CLASS_ARMOR && proto->Class != ITEM_CLASS_WEAPON)
        return 0.0f;
    if (proto->InventoryType == INVTYPE_BODY || proto->InventoryType == INVTYPE_TABARD)
        return 0.0f;
    // A Titan Grip warrior never wields a two-hander it cannot pair (the stock gear check's rule).
    if (bot->CanTitanGrip() && proto->InventoryType == INVTYPE_2HWEAPON && !IsTitanGripWeapon(proto))
        return 0.0f;
    if (!CanWear(bot, botAI, proto))
        return 0.0f;

    uint8 const slot = botAI->FindEquipSlot(proto, NULL_SLOT, true);
    if (slot == NULL_SLOT)
        return 0.0f;

    StatsWeightCalculator calculator(bot);
    calculator.SetItemSetBonus(false);
    calculator.SetOverflowPenalty(false);
    if (sRandomPlayerbotMgr.IsSpecPvp(bot->GetGUID().GetCounter(), bot->getClass()))
        calculator.SetPvpSpec(true);

    auto worn = [bot](uint8 s) { return bot->GetItemByPos(INVENTORY_SLOT_BAG_0, s); };
    Item* const mainHand = worn(EQUIPMENT_SLOT_MAINHAND);
    Item* const offHand = worn(EQUIPMENT_SLOT_OFFHAND);

    float replaced = 0.0f;
    if (slot == EQUIPMENT_SLOT_FINGER1 || slot == EQUIPMENT_SLOT_FINGER2)
        replaced = std::min(ScoreWorn(calculator, worn(EQUIPMENT_SLOT_FINGER1), EQUIPMENT_SLOT_FINGER1),
                            ScoreWorn(calculator, worn(EQUIPMENT_SLOT_FINGER2), EQUIPMENT_SLOT_FINGER2));
    else if (slot == EQUIPMENT_SLOT_TRINKET1 || slot == EQUIPMENT_SLOT_TRINKET2)
        replaced = std::min(ScoreWorn(calculator, worn(EQUIPMENT_SLOT_TRINKET1), EQUIPMENT_SLOT_TRINKET1),
                            ScoreWorn(calculator, worn(EQUIPMENT_SLOT_TRINKET2), EQUIPMENT_SLOT_TRINKET2));
    else if (proto->InventoryType == INVTYPE_2HWEAPON && !(bot->CanTitanGrip() && IsTitanGripWeapon(proto)))
        replaced = ScoreWorn(calculator, mainHand, EQUIPMENT_SLOT_MAINHAND) +
                   ScoreWorn(calculator, offHand, EQUIPMENT_SLOT_OFFHAND);
    else if (slot == EQUIPMENT_SLOT_MAINHAND || slot == EQUIPMENT_SLOT_OFFHAND)
    {
        bool const oneHander =
            proto->InventoryType == INVTYPE_WEAPON || (proto->InventoryType == INVTYPE_2HWEAPON && bot->CanTitanGrip());
        if (WearsBlockingTwoHander(bot, mainHand))
            replaced = ScoreWorn(calculator, mainHand, EQUIPMENT_SLOT_MAINHAND);
        else if (oneHander && bot->CanDualWield())
            replaced = std::min(ScoreWorn(calculator, mainHand, EQUIPMENT_SLOT_MAINHAND),
                                ScoreWorn(calculator, offHand, EQUIPMENT_SLOT_OFFHAND));
        else
            replaced = ScoreWorn(calculator, worn(slot), slot);
    }
    else
        replaced = ScoreWorn(calculator, worn(slot), slot);

    float const gain = calculator.CalculateItem(proto->ItemId, 0, slot) - replaced;
    return gain > 0.0f ? gain : 0.0f;
}

uint32 Pick(Player* bot, PlayerbotAI* botAI, Quest const* quest, bool& upgrade)
{
    upgrade = false;
    if (!quest || !quest->GetRewChoiceItemsCount())
        return 0;

    // A dailies bot also counts the gold inside a choice it would open (Champion's Purse 10g against Champion's Writ).
    bool const countMoney = RunsDailies(botAI);

    int32 bestUpgrade = -1;
    float bestGain = 0.0f;
    int32 bestValue = -1;
    uint32 bestPrice = 0;

    for (uint32 i = 0; i < QUEST_REWARD_CHOICES_COUNT; ++i)
    {
        uint32 const itemId = quest->RewardChoiceItemId[i];
        ItemTemplate const* proto = itemId ? sObjectMgr->GetItemTemplate(itemId) : nullptr;
        if (!proto)
            continue;

        float const gain = UpgradeGain(bot, botAI, proto);
        if (gain > bestGain)
        {
            bestUpgrade = static_cast<int32>(i);
            bestGain = gain;
        }

        uint32 each = proto->SellPrice;
        if (countMoney)
            each += (proto->MinMoneyLoot + proto->MaxMoneyLoot) / 2;
        uint32 const price = each * std::max<uint32>(quest->RewardChoiceItemCount[i], 1);
        if (bestValue < 0 || price > bestPrice)
        {
            bestValue = static_cast<int32>(i);
            bestPrice = price;
        }
    }

    if (bestUpgrade >= 0)
    {
        upgrade = true;
        return static_cast<uint32>(bestUpgrade);
    }
    return bestValue >= 0 ? static_cast<uint32>(bestValue) : 0;
}

void EquipPicked(PlayerbotAI* botAI, Quest const* quest, uint32 choice)
{
    if (!botAI || !quest || choice >= QUEST_REWARD_CHOICES_COUNT)
        return;
    if (!TofuAutonomousAlt::IsAutoBehaviorOn(botAI->GetBot(), TofuAutonomousAlt::AutoBehavior::Equip))
        return;
    uint32 const itemId = quest->RewardChoiceItemId[choice];
    if (!itemId)
        return;
    EquipAction(botAI).EquipItems({itemId});
}
}  // namespace TofuQuestReward
