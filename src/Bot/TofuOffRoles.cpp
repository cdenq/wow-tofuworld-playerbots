/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuOffRoles.h"

#include <utility>

namespace TofuOffRoles
{
namespace
{
// Written once at startup, before any bot logs in.
std::function<OffRole(Player* player)> offRoleLookup;
}  // namespace

void SetLookup(std::function<OffRole(Player* player)> lookup) { offRoleLookup = std::move(lookup); }

OffRole Of(Player* player) { return offRoleLookup && player ? offRoleLookup(player) : OffRole::None; }
}  // namespace TofuOffRoles
