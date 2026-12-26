/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: the rules of random-bot temperament and modes as plain functions (no core types, no database), used by
// TofuTemperament and TofuModes, so they compile and run alone with a stub Define.h.

#ifndef _PLAYERBOT_TOFUTEMPERAMENTRULES_H
#define _PLAYERBOT_TOFUTEMPERAMENTRULES_H

#include "Define.h"

#include <array>
#include <random>
#include <vector>

namespace TofuTemperament
{
// Whom a bot starts a fight with. The order is the order of the weights in the conf.
enum class Disposition : uint8
{
    PASSIVE = 0,
    DEFENSIVE,
    FEARFUL,
    HONORABLE,
    AGGRESSIVE,
    FOOLHARDY,
};
constexpr uint32 DISPOSITION_COUNT = 6;

// What it does at low health against a player.
enum class Nerve : uint8
{
    STALWART = 0,
    SKITTISH,
    CALCULATING,
};
constexpr uint32 NERVE_COUNT = 3;

// What it does after it died.
enum class Tenacity : uint8
{
    STUBBORN = 0,
    STEADY,
    FLIGHTY,
};
constexpr uint32 TENACITY_COUNT = 3;

enum class AfterDeath : uint8
{
    CONTINUE = 0,
    RELOCATE,
    QUIT,
};

constexpr int32 YELLOW_LEVELS = 2;     // honorable, and every bot against a Hardcore character
constexpr int32 AGGRESSIVE_ABOVE = 4;  // aggressive bots attack up to this many levels above their own

// `diff` is the target's level minus the bot's in every function below.

// Whether the disposition starts a fight. The level cap is separate (WithinLevelCap). `parity`: only with a character of
// its exact level (elites).
bool Attacks(Disposition disposition, int32 diff, bool parity = false);

// Whether the bot runs when such a character comes near.
bool RunsFrom(Disposition disposition, int32 diff);

// False for a target `cap` or more levels below the bot; cap 0 means no cap.
bool WithinLevelCap(int32 diff, uint32 cap);

// Whether the bot runs in a fight with players. `wasRunning`: it already ran at the last check of this fight.
// `enemyHealth`: the health of the healthiest player it fights.
bool NerveRuns(Nerve nerve, bool wasRunning, float health, float enemyHealth, float nerveHealth);

// `roll` is 0 to 99, `comebacks` how often it already came back against this killer. `neverQuits` (elites): it comes back
// every time until its tenacity's limit, then leaves.
AfterDeath AfterDeathOutcome(Tenacity tenacity, uint32 comebacks, uint32 roll, bool neverQuits = false);

// An index picked by weight, or `fallback` when every weight is 0.
uint32 PickWeighted(std::vector<double> const& weights, uint32 fallback, std::mt19937& rng);
}  // namespace TofuTemperament

namespace TofuModes
{
enum class Mode : uint8
{
    NONE = 0,  // just logged in
    WORLD,
    CITY,
    HUNTING,
};
constexpr uint32 MODE_COUNT = 4;

using Shares = std::array<uint32, MODE_COUNT>;      // percent of time per mode, NONE unused
using MeanStays = std::array<double, MODE_COUNT>;   // minutes per stay, NONE unused

// The next mode, the current one included: weight share / mean stay, so that time follows the shares. WORLD when no
// other mode is possible.
Mode NextMode(Shares const& shares, MeanStays const& means, bool mayCity, bool mayHunt, std::mt19937& rng);
}  // namespace TofuModes

#endif
