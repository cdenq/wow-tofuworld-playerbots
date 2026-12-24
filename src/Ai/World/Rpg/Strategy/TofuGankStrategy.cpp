/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: gankers (random-bot map gankers and assassins, and autonomous alts) for mod-autonomous-altbots.
// See TofuGankStrategy.h.

#include "TofuGankStrategy.h"

#include "ObjectAccessor.h"
#include "Playerbots.h"
#include "Timer.h"
#include "TofuAutonomousAlt.h"
#include "TofuTemperament.h"

namespace
{
constexpr float GANK_READY_HEALTH_PCT = 60.0f;  // below this the stock "eat" (relevance 4.1) gets to run first
constexpr float GANK_ATTACK_DISTANCE = 40.0f;   // closer than this, with line of sight, the combat engine takes over
constexpr uint32 GANK_SCAN_INTERVAL_MS = 2000;
constexpr uint32 GANK_FLEE_MIN_PLAYERS = 2;
}  // namespace

void TofuGankStrategy::InitTriggers(std::vector<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("tofu gank hunt", {NextAction("tofu gank hunt", ACTION_HIGH + 4)}));
    triggers.push_back(new TriggerNode("tofu gank flee", {NextAction("tofu hardcore flee", ACTION_EMERGENCY + 4)}));
}

bool TofuGankHuntTrigger::IsActive()
{
    if (!bot->IsAlive() || bot->IsInCombat() || bot->IsInFlight())
        return false;

    if (bot->GetHealthPct() < GANK_READY_HEALTH_PCT)
        return false;

    return TofuAutonomousAlt::IsHunting(bot);
}

bool TofuGankFleeTrigger::IsActive()
{
    if (!bot->IsAlive() || !bot->IsInCombat() || !TofuAutonomousAlt::IsGanker(bot))
        return false;

    // A random bot goes by its nerve ("tofu run").
    if (TofuTemperament::Applies(bot))
        return false;

    if (bot->GetHealthPct() >= TofuAutonomousAlt::GetGankSettings().fleeHealthPct)
        return false;

    uint32 players = 0;
    for (ObjectGuid const& guid : AI_VALUE(GuidVector, "attackers"))
        if (guid.IsPlayer() && ++players >= GANK_FLEE_MIN_PLAYERS)
            return true;

    return false;
}

bool TofuGankHuntAction::isUseful() { return !sPlayerbotAIConfig.IsPvpProhibited(bot->GetZoneId(), bot->GetAreaId()); }

bool TofuGankHuntAction::Execute(Event /*event*/)
{
    Player* victim = _victim ? ObjectAccessor::FindPlayer(_victim) : nullptr;
    if (victim && !TofuAutonomousAlt::IsGankVictim(bot, victim, true))
        victim = nullptr;

    if (!victim)
    {
        if (_victim)
            // The victim may be from an earlier hunt; a claim on another one stays.
            TofuAutonomousAlt::ReleaseGankTarget(bot->GetGUID().GetCounter(), _victim.GetCounter());

        _victim.Clear();
        uint32 const now = getMSTime();
        if (now < _nextScan)
            return false;

        _nextScan = now + GANK_SCAN_INTERVAL_MS;
        victim = TofuAutonomousAlt::FindGankVictim(bot);
        if (!victim || !TofuAutonomousAlt::ClaimGankTarget(bot, victim))
            return false;

        _victim = victim->GetGUID();
    }

    if (bot->IsWithinDist(victim, GANK_ATTACK_DISTANCE) && bot->IsWithinLOSInMap(victim))
        return Attack(victim);

    return MoveNear(victim, GANK_ATTACK_DISTANCE / 2.0f);
}
