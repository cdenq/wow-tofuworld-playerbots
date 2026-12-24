/*
 * Tofu Worldview: what a player lets his own bots wear, roll for, and loot. See TofuGearRules.h.
 */

#include "TofuGearRules.h"

#include "Item.h"
#include "ItemTemplate.h"

#include <utility>

namespace TofuGearRules
{
namespace
{
// Set once at startup, before any bot is in the world.
std::function<Wear(Player*)> wearLookup;
std::function<bool(Player*, Item const*)> tradedLookup;
std::function<Roll(Player*)> rollLookup;
std::function<bool(Player*)> takesAllLookup;

// Bound already, or gear that never binds. Bind on pickup counts by its template, because it is bound only once it is stored.
bool Bound(Item const* item)
{
    if (item->IsSoulBound() || item->IsBoundAccountWide())
        return true;
    switch (item->GetTemplate()->Bonding)
    {
        case NO_BIND:
        case BIND_WHEN_PICKED_UP:
        case BIND_QUEST_ITEM:
        case BIND_QUEST_ITEM1:
            return true;
        default:
            return false;
    }
}
}  // namespace

void SetWearLookup(std::function<Wear(Player*)> lookup) { wearLookup = std::move(lookup); }
void SetTradedLookup(std::function<bool(Player*, Item const*)> lookup) { tradedLookup = std::move(lookup); }
void SetRollLookup(std::function<Roll(Player*)> lookup) { rollLookup = std::move(lookup); }
void SetTakesAllLookup(std::function<bool(Player*)> lookup) { takesAllLookup = std::move(lookup); }

bool MayWear(Player* bot, Item const* item)
{
    Wear const wear = wearLookup && bot ? wearLookup(bot) : Wear::Anything;
    if (wear == Wear::Anything || !item || Bound(item))
        return true;
    return wear == Wear::Traded && tradedLookup && tradedLookup(bot, item);
}

Roll RollOf(Player* bot) { return rollLookup && bot ? rollLookup(bot) : Roll::Stock; }

bool TakesAll(Player* bot) { return takesAllLookup && bot && takesAllLookup(bot); }
}  // namespace TofuGearRules
