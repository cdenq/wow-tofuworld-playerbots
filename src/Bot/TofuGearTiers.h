/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: random bots get a gear tier from 1 (undergeared) to 5 (overgeared), elites (TofuElites) one from 6 to 9.
// The tier picks each slot's quality, how far behind the bot's level its gear is, and for elites its item level, when
// PlayerbotFactory gears a random bot.

#ifndef _PLAYERBOT_TOFUGEARTIERS_H
#define _PLAYERBOT_TOFUGEARTIERS_H

#include "Define.h"

#include <vector>

class Player;

namespace TofuGearTiers
{
constexpr uint32 ROLLED_TIER_COUNT = 5;  // of the bots that are no elites
constexpr uint32 TIER_COUNT = 9;

// Reads Playerbots.TofuGearTiers.* (PlayerbotAIConfig::Initialize).
void Load();

bool Enabled();
bool RegearOnLogin();

// 1 to 9 for a random bot (not an autonomous alt) while enabled, else 0. The tier of an elite's own, the stored tier of a
// bot in TofuPopulation, else 1 to 5 taken from the GUID.
uint32 TierOf(Player* bot);

// 1 to 5 from the GUID and the tier weights: never changes for a character and needs no storage.
uint32 TierFromGuid(uint32 guid);

// The highest quality the tier can roll.
int32 MaxQuality(uint32 tier);

// One search for a slot's gear.
struct SearchStep
{
    int32 quality = 0;
    uint32 minItemLevel = 0;  // 0 and 0: any
    uint32 maxItemLevel = 0;
};

// The searches for one slot, in order, the first with a quality rolled from the tier's weights: that quality, then up to
// green when it is below green, then down. So epic falls back to blue and green, gray to white and green. A tier with an
// item level window first tries the windows of the lower tiers that have one, then any item level.
std::vector<SearchStep> SearchSteps(uint32 tier);

// How many levels below the bot's level the top of its gear's level window is.
uint32 LevelLag(uint32 tier);

bool AllowsEnchants(uint32 tier);

// How many of 100 (or whatever the five add up to) bots get each tier, tier 1 first: Playerbots.TofuGearTiers.Weights.
std::vector<uint32> Weights();

// While it lives, TierOf returns `tier` for this bot, whatever kind of bot it is and also with the feature off, on this
// thread only. For a module that gears a class bot by a tier it picked: hold one around the PlayerbotFactory calls.
class ScopedTier
{
public:
    ScopedTier(Player* bot, uint32 tier);
    ~ScopedTier();
    ScopedTier(ScopedTier const&) = delete;
    ScopedTier& operator=(ScopedTier const&) = delete;
};
}  // namespace TofuGearTiers

#endif
