/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuTemperamentRules.h"

#include <algorithm>

namespace TofuTemperament
{
bool Attacks(Disposition disposition, int32 diff, bool parity)
{
    if (parity && diff)
        return false;

    switch (disposition)
    {
        case Disposition::FEARFUL:
            return diff < -YELLOW_LEVELS;
        case Disposition::HONORABLE:
            return diff >= -YELLOW_LEVELS && diff <= YELLOW_LEVELS;
        case Disposition::AGGRESSIVE:
            return diff <= AGGRESSIVE_ABOVE;
        case Disposition::FOOLHARDY:
            return true;
        default:
            return false;
    }
}

bool RunsFrom(Disposition disposition, int32 diff)
{
    switch (disposition)
    {
        case Disposition::FEARFUL:
            return diff >= -YELLOW_LEVELS;
        case Disposition::AGGRESSIVE:
            return diff > AGGRESSIVE_ABOVE;
        default:
            return false;
    }
}

bool WithinLevelCap(int32 diff, uint32 cap) { return !cap || diff > -static_cast<int32>(cap); }

bool NerveRuns(Nerve nerve, bool wasRunning, float health, float enemyHealth, float nerveHealth)
{
    constexpr float REJOIN_HEALTH = 65.0f;
    constexpr float REJOIN_ENEMY_HEALTH = 30.0f;
    constexpr float RUN_ENEMY_HEALTH = 40.0f;

    switch (nerve)
    {
        case Nerve::SKITTISH:
            return wasRunning || health < nerveHealth;
        case Nerve::CALCULATING:
            if (wasRunning)
                return health < REJOIN_HEALTH && enemyHealth > REJOIN_ENEMY_HEALTH;
            return health < nerveHealth && enemyHealth > RUN_ENEMY_HEALTH;
        default:
            return false;
    }
}

AfterDeath AfterDeathOutcome(Tenacity tenacity, uint32 comebacks, uint32 roll, bool neverQuits)
{
    struct Profile
    {
        uint32 continuePct;
        uint32 relocatePct;  // the rest quits
        uint32 maxComebacks;
    };
    constexpr std::array<Profile, TENACITY_COUNT> PROFILES = {{{70, 25, 4}, {50, 40, 3}, {30, 50, 2}}};

    Profile const& profile = PROFILES[std::min<uint32>(static_cast<uint32>(tenacity), TENACITY_COUNT - 1)];
    if (neverQuits || roll < profile.continuePct)
        return comebacks < profile.maxComebacks ? AfterDeath::CONTINUE : AfterDeath::RELOCATE;
    return roll < profile.continuePct + profile.relocatePct ? AfterDeath::RELOCATE : AfterDeath::QUIT;
}

uint32 PickWeighted(std::vector<double> const& weights, uint32 fallback, std::mt19937& rng)
{
    double sum = 0.0;
    for (double weight : weights)
        sum += weight;
    if (sum <= 0.0)
        return fallback;

    double roll = std::uniform_real_distribution<double>(0.0, sum)(rng);
    uint32 last = fallback;
    for (std::size_t i = 0; i < weights.size(); ++i)
    {
        if (weights[i] <= 0.0)
            continue;
        last = static_cast<uint32>(i);
        if (roll < weights[i])
            return last;
        roll -= weights[i];
    }
    return last;
}
}  // namespace TofuTemperament

namespace TofuModes
{
Mode NextMode(Shares const& shares, MeanStays const& means, bool mayCity, bool mayHunt, std::mt19937& rng)
{
    std::vector<double> weights(MODE_COUNT, 0.0);
    for (uint32 i = 1; i < MODE_COUNT; ++i)
        weights[i] = shares[i] / std::max(means[i], 0.1);
    if (!mayCity)
        weights[static_cast<uint32>(Mode::CITY)] = 0.0;
    if (!mayHunt)
        weights[static_cast<uint32>(Mode::HUNTING)] = 0.0;
    return static_cast<Mode>(TofuTemperament::PickWeighted(weights, static_cast<uint32>(Mode::WORLD), rng));
}
}  // namespace TofuModes
