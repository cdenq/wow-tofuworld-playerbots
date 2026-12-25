/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: a DPS that could also tank or heal, for its place in a formation. mod-tofubots-adjustments sets the
// lookup at startup; without it nobody has an off role.

#ifndef PLAYERBOTS_TOFUOFFROLES_H
#define PLAYERBOTS_TOFUOFFROLES_H

#include "Define.h"

#include <functional>

class Player;

namespace TofuOffRoles
{
enum class OffRole : uint8
{
    None,
    Tank,    // a melee DPS
    Healer,  // a ranged DPS
};

void SetLookup(std::function<OffRole(Player* player)> lookup);

// Any thread.
OffRole Of(Player* player);
}  // namespace TofuOffRoles

#endif
