/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: gankers (random-bot map gankers and assassins, and autonomous alts) for mod-autonomous-altbots.
// See TofuGankStrategy.h.

#include "TofuGankStrategy.h"

#include <algorithm>

#include "ObjectAccessor.h"
#include "Playerbots.h"
#include "Timer.h"
#include "TofuAutonomousAlt.h"
#include "TofuEliteFights.h"
#include "TofuTemperament.h"

namespace
{
constexpr float GANK_READY_HEALTH_PCT = 60.0f;  // below this the stock "eat" (relevance 4.1) gets to run first
constexpr float GANK_ATTACK_DISTANCE = 40.0f;   // closer than this, with line of sight, the combat engine takes over
constexpr float GANK_WAIT_DISTANCE = 60.0f;     // as close as it comes to a victim it cannot attack now
constexpr float GANK_PROGRESS = 5.0f;           // yards nearer that count as progress
constexpr float GANK_LEAVE_SPOT = 50.0f;        // a bot that stays this close to one spot gets nowhere
constexpr float GANK_JUMP = 100.0f;             // a longer step than this was a teleport
constexpr float GANK_RETARGET_MIN = 10.0f;      // the ride follows a victim that moved this far, or this share of the way
constexpr float GANK_RETARGET_SHARE = 0.15f;
constexpr uint32 GANK_STUCK_MS = 90 * IN_MILLISECONDS;
constexpr uint32 GANK_RIDE_GAP_MS = 10 * IN_MILLISECONDS;  // a longer pause (a fight, a meal) is not being stuck
constexpr uint32 GANK_SCAN_INTERVAL_MS = 2000;
constexpr uint32 GANK_FLEE_MIN_PLAYERS = 2;
}  // namespace

void TofuGankStrategy::InitTriggers(std::vector<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("tofu gank hunt", {NextAction("tofu gank hunt", ACTION_HIGH + 4), NextAction("tofu gank ride", ACTION_HIGH + 3)}));
    triggers.push_back(new TriggerNode("tofu gank flee", {NextAction("tofu hardcore flee", ACTION_EMERGENCY + 4)}));
}

bool TofuGankHuntTrigger::IsActive()
{
    if (!bot->IsAlive() || bot->IsInCombat() || bot->IsInFlight())
        return false;

    if (bot->GetHealthPct() < GANK_READY_HEALTH_PCT)
        return false;

    return TofuAutonomousAlt::IsHunting(bot) && TofuElites::IsRallied(bot);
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
    if (TofuAutonomousAlt::GetGankTier(bot) == TofuAutonomousAlt::GankTier::ALT)
        return HuntAsAlt();

    ObjectGuid const claimed = TofuAutonomousAlt::GetGankClaim(bot->GetGUID().GetCounter()).victim;
    Player* victim = claimed ? ObjectAccessor::GetPlayer(*bot, claimed) : nullptr;
    if (!victim || !bot->IsWithinDist(victim, GANK_ATTACK_DISTANCE) ||
        !TofuAutonomousAlt::IsGankVictim(bot, victim, true) || !bot->IsWithinLOSInMap(victim))
        return false;

    return Attack(victim);
}

bool TofuGankHuntAction::HuntAsAlt()
{
    Player* victim = _victim ? ObjectAccessor::GetPlayer(*bot, _victim) : nullptr;
    if (victim && !TofuAutonomousAlt::IsGankVictim(bot, victim, true))
        victim = nullptr;

    if (!victim)
    {
        _victim.Clear();
        uint32 const now = getMSTime();
        if (now < _nextScan)
            return false;

        _nextScan = now + GANK_SCAN_INTERVAL_MS;
        victim = TofuAutonomousAlt::FindGankVictim(bot);
        if (!victim)
            return false;

        _victim = victim->GetGUID();
    }

    if (bot->IsWithinDist(victim, GANK_ATTACK_DISTANCE) && bot->IsWithinLOSInMap(victim))
        return Attack(victim);

    return MoveNear(victim, GANK_ATTACK_DISTANCE / 2.0f);
}

bool TofuGankRideAction::isUseful()
{
    // Once it attacks, the combat strategies decide where it stands.
    return botAI->GetState() != BOT_STATE_COMBAT &&
           !TofuAutonomousAlt::GetGankClaim(bot->GetGUID().GetCounter()).victim.IsEmpty();
}

bool TofuGankRideAction::Execute(Event /*event*/)
{
    ObjectGuid::LowType const guid = bot->GetGUID().GetCounter();
    TofuAutonomousAlt::GankClaim const claim = TofuAutonomousAlt::GetGankClaim(guid);
    Player* victim = ObjectAccessor::GetPlayer(*bot, claim.victim);
    if (!victim || !TofuAutonomousAlt::CanReachGankVictim(victim))
        return false;

    if (claim.zoneId && victim->GetZoneId() != claim.zoneId)
        return false;

    if (bot->IsWithinDist(victim, GANK_WAIT_DISTANCE) && !TofuAutonomousAlt::IsGankVictim(bot, victim, true))
    {
        if (claim.stuck)
            TofuAutonomousAlt::SetGankRideStuck(guid, false);
        _victim.Clear();
        return false;
    }

    uint32 const now = getMSTime();
    WorldPosition const own(bot);
    WorldPosition const position(victim);
    float const toVictim = bot->GetExactDist(victim);
    bool const sameRide = _victim == claim.victim && _destination.GetMapId() == bot->GetMapId() &&
                          getMSTimeDiff(_lastRide, now) < GANK_RIDE_GAP_MS && own.GetExactDist(_last) < GANK_JUMP;
    _lastRide = now;
    _last = own;
    if (!sameRide)
    {
        _victim = claim.victim;
        _anchor = own;
        _progressAt = now;
        _anchorAt = now;
    }

    // The destination stays while the victim is about there, or every step of it would start the path over.
    if (!sameRide ||
        position.GetExactDist(_destination) > std::max(GANK_RETARGET_MIN, toVictim * GANK_RETARGET_SHARE))
    {
        _destination = position;
        _nearest = toVictim;
    }

    bool progress = false;
    float const left = bot->GetExactDist(_destination);
    if (left + GANK_PROGRESS < _nearest)
    {
        _nearest = left;
        _progressAt = now;
        progress = true;
    }

    // Pacing below a moving victim comes nearer again and again, but does not leave the spot.
    if (own.GetExactDist(_anchor) > GANK_LEAVE_SPOT)
    {
        _anchor = own;
        _anchorAt = now;
    }

    if (getMSTimeDiff(_progressAt, now) >= GANK_STUCK_MS || getMSTimeDiff(_anchorAt, now) >= GANK_STUCK_MS)
    {
        _progressAt = now;
        _anchorAt = now;
        TofuAutonomousAlt::SetGankRideStuck(guid, true);  // the module decides
        return false;
    }

    if (progress && claim.stuck)
        TofuAutonomousAlt::SetGankRideStuck(guid, false);

    return MoveFarTo(_destination, false);
}
