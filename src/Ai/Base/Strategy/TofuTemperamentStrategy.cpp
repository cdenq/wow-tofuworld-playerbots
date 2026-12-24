/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuTemperamentStrategy.h"

#include "Creature.h"
#include "GameGraveyard.h"
#include "Playerbots.h"
#include "TofuTemperament.h"
#include "Timer.h"
#include "TravelMgr.h"

#include <algorithm>
#include <cmath>

namespace
{
constexpr float ACTION_RUN = ACTION_DISPEL + 6.0f;  // over attacks and normal heals, under emergency spells
constexpr float RUN_STEP = 30.0f;
constexpr uint32 RUN_STEP_MS = 3500;
constexpr float ENEMY_RANGE = 80.0f;
constexpr float SHELTER_RANGE = 600.0f;  // a farther guard, flight master, or graveyard is no help
constexpr float SHELTER_REACHED = 10.0f;

// The nearest friendly guard in sight, flight master, or graveyard.
bool FindShelter(Player* bot, GuidVector const& npcs, float& x, float& y)
{
    float best = SHELTER_RANGE;
    bool found = false;
    auto const consider = [&](float px, float py)
    {
        float const distance = bot->GetExactDist2d(px, py);
        if (distance >= best)
            return;
        best = distance;
        x = px;
        y = py;
        found = true;
    };

    for (ObjectGuid const& guid : npcs)
    {
        Creature* npc = ObjectAccessor::GetCreature(*bot, guid);
        if (npc && npc->IsAlive() && npc->IsGuard() && npc->IsFriendlyTo(bot))
            consider(npc->GetPositionX(), npc->GetPositionY());
    }
    if (found)
        return true;

    if (auto const* flightMaster = sTravelMgr.GetNearestFlightMasterInfo(bot))
        consider(flightMaster->pos.GetPositionX(), flightMaster->pos.GetPositionY());
    if (GraveyardStruct const* grave = sGraveyard->GetClosestGraveyard(bot, bot->GetTeamId()))
        if (grave->Map == bot->GetMapId())
            consider(grave->x, grave->y);
    return found;
}
}  // namespace

void TofuTemperamentStrategy::InitTriggers(std::vector<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("tofu run", {NextAction("tofu run", ACTION_RUN)}));
    triggers.push_back(new TriggerNode("tofu greet", {NextAction("tofu greet", ACTION_RUN)}));
}

bool TofuRunTrigger::IsActive() { return TofuTemperament::UpdateRunning(bot); }

bool TofuGreetTrigger::IsActive() { return !bot->IsInCombat() && TofuTemperament::Applies(bot); }

bool TofuGreetAction::Execute(Event /*event*/) { return TofuTemperament::GreetNearbyPlayer(bot); }

bool TofuRunAction::Execute(Event /*event*/)
{
    // One step at a time; the trigger decides when to stop. Any other movement is replaced.
    uint32 const now = getMSTime();
    if (now < _stepUntil && bot->isMoving() && !bot->GetVictim())
        return true;

    Player* enemy = TofuTemperament::NearestEnemy(bot, ENEMY_RANGE);
    if (!enemy)
        return false;

    float dx = bot->GetPositionX() - enemy->GetPositionX();
    float dy = bot->GetPositionY() - enemy->GetPositionY();
    float length = std::sqrt(dx * dx + dy * dy);
    if (length < 0.1f)
    {
        dx = std::cos(bot->GetOrientation() + static_cast<float>(M_PI));
        dy = std::sin(bot->GetOrientation() + static_cast<float>(M_PI));
        length = 1.0f;
    }
    dx /= length;
    dy /= length;

    float step = RUN_STEP;
    float shelterX = 0.0f;
    float shelterY = 0.0f;
    if (FindShelter(bot, AI_VALUE(GuidVector, "nearest npcs"), shelterX, shelterY))
    {
        float const sx = shelterX - bot->GetPositionX();
        float const sy = shelterY - bot->GetPositionY();
        float const distance = std::sqrt(sx * sx + sy * sy);
        // Only a shelter that does not lie past the enemy.
        if (distance > SHELTER_REACHED && (sx * dx + sy * dy) / distance > -0.3f)
        {
            dx = sx / distance;
            dy = sy / distance;
            step = std::min(step, distance);
        }
    }

    float const x = bot->GetPositionX() + dx * step;
    float const y = bot->GetPositionY() + dy * step;
    float z = bot->GetPositionZ();
    bot->UpdateAllowedPositionZ(x, y, z);

    if (bot->IsNonMeleeSpellCast(false))
        bot->InterruptNonMeleeSpells(false);
    bot->AttackStop();

    if (!MoveTo(bot->GetMapId(), x, y, z, false, false, false, false, MovementPriority::MOVEMENT_FORCED))
        return false;

    _stepUntil = now + RUN_STEP_MS;
    return true;
}
