/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuGearTiers.h"

#include "Config.h"
#include "Log.h"
#include "Player.h"
#include "Random.h"
#include "RandomPlayerbotMgr.h"
#include "SharedDefines.h"
#include "TofuAutonomousAlt.h"
#include "TofuPopulation.h"

#include <algorithm>
#include <array>
#include <sstream>
#include <string>

namespace
{
constexpr uint32 QUALITY_COUNT = 5;  // gray, white, green, blue, epic

struct Tier
{
    std::array<uint32, QUALITY_COUNT> qualityWeights{};
    uint32 levelLag = 0;
    bool enchants = false;
};

struct Settings
{
    bool enabled = false;
    bool regearOnLogin = false;
    std::array<uint32, TofuGearTiers::TIER_COUNT> tierWeights{7, 24, 38, 24, 7};
    std::array<Tier, TofuGearTiers::TIER_COUNT> tiers{};
};

Settings settings;

char const* const TIER_DEFAULTS[TofuGearTiers::TIER_COUNT] = {
    "25,25,50,0,0;8;0", "0,25,75,0,0;5;0", "0,0,90,10,0;2;0", "0,0,50,50,0;1;1", "0,0,10,65,25;0;1"};

std::vector<uint32> ParseNumbers(std::string const& text)
{
    std::vector<uint32> out;
    std::stringstream stream(text);
    std::string part;
    while (std::getline(stream, part, ','))
    {
        try
        {
            out.push_back(static_cast<uint32>(std::max(0L, std::stol(part))));
        }
        catch (...)
        {
            out.push_back(0);
        }
    }
    return out;
}

// "gray,white,green,blue,epic;lag;enchants"
bool ParseTier(std::string const& text, Tier& tier)
{
    std::stringstream stream(text);
    std::string weights, lag, enchants;
    std::getline(stream, weights, ';');
    std::getline(stream, lag, ';');
    std::getline(stream, enchants, ';');

    std::vector<uint32> const numbers = ParseNumbers(weights);
    if (numbers.size() != QUALITY_COUNT)
        return false;

    uint32 sum = 0;
    for (uint32 i = 0; i < QUALITY_COUNT; ++i)
    {
        tier.qualityWeights[i] = numbers[i];
        sum += numbers[i];
    }
    if (!sum)
        return false;

    std::vector<uint32> const lagNumber = ParseNumbers(lag);
    tier.levelLag = lagNumber.empty() ? 0 : std::min<uint32>(lagNumber[0], 40);
    std::vector<uint32> const enchantNumber = ParseNumbers(enchants);
    tier.enchants = !enchantNumber.empty() && enchantNumber[0] != 0;
    return true;
}

uint32 PickWeighted(uint32 const* weights, uint32 count, uint32 roll)
{
    uint32 sum = 0;
    for (uint32 i = 0; i < count; ++i)
        sum += weights[i];
    if (!sum)
        return 0;

    roll %= sum;
    for (uint32 i = 0; i < count; ++i)
    {
        if (roll < weights[i])
            return i;
        roll -= weights[i];
    }
    return count - 1;
}

// ScopedTier: the bot (GUID counter) and tier in force on this thread, 0 for none.
thread_local ObjectGuid::LowType scopedGuid = 0;
thread_local uint32 scopedTier = 0;

Tier const& TierData(uint32 tier) { return settings.tiers[std::clamp<uint32>(tier, 1, TofuGearTiers::TIER_COUNT) - 1]; }
}  // namespace

namespace TofuGearTiers
{
void Load()
{
    Settings loaded;
    loaded.enabled = sConfigMgr->GetOption<bool>("Playerbots.TofuGearTiers.Enable", false);
    loaded.regearOnLogin = sConfigMgr->GetOption<bool>("Playerbots.TofuGearTiers.RegearOnLogin", false);

    std::vector<uint32> const weights =
        ParseNumbers(sConfigMgr->GetOption<std::string>("Playerbots.TofuGearTiers.Weights", "7,24,38,24,7"));
    uint32 weightSum = 0;
    for (uint32 weight : weights)
        weightSum += weight;
    if (weights.size() == TIER_COUNT && weightSum)
    {
        for (uint32 i = 0; i < TIER_COUNT; ++i)
            loaded.tierWeights[i] = weights[i];
    }
    else
        LOG_ERROR("playerbots", "TofuGearTiers: Playerbots.TofuGearTiers.Weights needs 5 numbers; using 7,24,38,24,7.");

    for (uint32 i = 0; i < TIER_COUNT; ++i)
    {
        std::string const key = "Playerbots.TofuGearTiers.Tier" + std::to_string(i + 1);
        std::string const text = sConfigMgr->GetOption<std::string>(key, TIER_DEFAULTS[i]);
        if (!ParseTier(text, loaded.tiers[i]))
        {
            LOG_ERROR("playerbots", "TofuGearTiers: cannot read {} = \"{}\"; using \"{}\".", key, text,
                      TIER_DEFAULTS[i]);
            ParseTier(TIER_DEFAULTS[i], loaded.tiers[i]);
        }
    }

    settings = loaded;
    if (settings.enabled)
        LOG_INFO("server.loading", "TofuGearTiers: enabled (weights {},{},{},{},{}; regear on login {}).",
                 settings.tierWeights[0], settings.tierWeights[1], settings.tierWeights[2], settings.tierWeights[3],
                 settings.tierWeights[4], settings.regearOnLogin ? 1 : 0);
    else
        LOG_INFO("server.loading", "TofuGearTiers: disabled.");
}

bool Enabled() { return settings.enabled; }

bool RegearOnLogin() { return settings.enabled && settings.regearOnLogin; }

std::vector<uint32> Weights() { return {settings.tierWeights.begin(), settings.tierWeights.end()}; }

ScopedTier::ScopedTier(Player* bot, uint32 tier)
{
    scopedGuid = bot && tier ? bot->GetGUID().GetCounter() : 0;
    scopedTier = scopedGuid ? std::min(tier, TIER_COUNT) : 0;
}

ScopedTier::~ScopedTier()
{
    scopedGuid = 0;
    scopedTier = 0;
}

uint32 TierOf(Player* bot)
{
    if (scopedTier && bot && bot->GetGUID().GetCounter() == scopedGuid)
        return scopedTier;

    if (!settings.enabled || !bot)
        return 0;

    ObjectGuid::LowType const guid = bot->GetGUID().GetCounter();
    if (TofuAutonomousAlt::IsEnabled(guid) || !sRandomPlayerbotMgr.IsRandomBot(bot))
        return 0;

    uint32 const stored = TofuPopulation::GearTier(guid);
    return stored ? std::min(stored, TIER_COUNT) : TierFromGuid(guid);
}

uint32 TierFromGuid(uint32 guid)
{
    // Spread consecutive GUIDs over the range before taking the weighted pick.
    uint32 hash = guid * 2654435761u;
    hash ^= hash >> 16;
    return PickWeighted(settings.tierWeights.data(), TIER_COUNT, hash) + 1;
}

int32 RollQuality(uint32 tier)
{
    Tier const& data = TierData(tier);
    return static_cast<int32>(PickWeighted(data.qualityWeights.data(), QUALITY_COUNT, urand(0, 0x7FFFFFFF))) +
           ITEM_QUALITY_POOR;
}

int32 MaxQuality(uint32 tier)
{
    Tier const& data = TierData(tier);
    for (int32 i = QUALITY_COUNT - 1; i >= 0; --i)
        if (data.qualityWeights[i])
            return i + ITEM_QUALITY_POOR;
    return ITEM_QUALITY_UNCOMMON;
}

std::vector<int32> SearchOrder(int32 rolled)
{
    std::vector<int32> order{rolled};
    if (rolled < ITEM_QUALITY_UNCOMMON)
        for (int32 quality = rolled + 1; quality <= ITEM_QUALITY_UNCOMMON; ++quality)
            order.push_back(quality);
    for (int32 quality = rolled - 1; quality >= ITEM_QUALITY_POOR; --quality)
        order.push_back(quality);
    return order;
}

uint32 LevelLag(uint32 tier) { return TierData(tier).levelLag; }

bool AllowsEnchants(uint32 tier) { return TierData(tier).enchants; }
}  // namespace TofuGearTiers
