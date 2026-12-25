/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuBattleDirector.h"

#include <atomic>

namespace
{
    std::atomic<TofuBattleDirector::AssignmentProvider> assignmentProvider{ nullptr };
    std::atomic<TofuBattleDirector::SpotProvider> spotProvider{ nullptr };
    std::atomic<TofuBattleDirector::ObeysPlayerCheck> obeysPlayerCheck{ nullptr };
}

void TofuBattleDirector::SetAssignmentProvider(AssignmentProvider provider) { assignmentProvider = provider; }

void TofuBattleDirector::SetSpotProvider(SpotProvider provider) { spotProvider = provider; }

void TofuBattleDirector::SetObeysPlayerCheck(ObeysPlayerCheck check) { obeysPlayerCheck = check; }

bool TofuBattleDirector::Assign(Player* bot, WsgTeamAssignment& assignment)
{
    AssignmentProvider const provider = assignmentProvider;
    return provider && bot && provider(bot, assignment);
}

bool TofuBattleDirector::SpotFor(Player* bot, Position& spot)
{
    SpotProvider const provider = spotProvider;
    return provider && bot && provider(bot, spot);
}

bool TofuBattleDirector::ObeysPlayer(Player* bot)
{
    ObeysPlayerCheck const check = obeysPlayerCheck;
    return check && bot && check(bot);
}
