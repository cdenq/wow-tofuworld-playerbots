/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: gankers for mod-autonomous-altbots (see Bot/TofuAutonomousAlt.h, Gankers).
// Strategy "tofu gank": the module adds it to the combat and non-combat engines of a ganker while it is on a hunt.
// - Trigger "tofu gank hunt" (out of combat, health at least GANK_READY_HEALTH_PCT):
//   - action "tofu gank hunt" attacks the victim when it is close. A random ganker's victim is the one it has claimed
//     (GetGankClaim); an alt picks one by FindGankVictim and also walks up to it.
//   - action "tofu gank ride" brings a random ganker to its claimed victim, however far it is on the same map, and keeps
//     it near while the victim cannot be attacked. It never teleports; a ride without progress sets GankClaim::stuck.
// - Trigger "tofu gank flee" (combat): health below fleeHealthPct with two or more enemy players attacking. Action:
//   the Hardcore flee step ("tofu hardcore flee").

#ifndef PLAYERBOTS_TOFUGANKSTRATEGY_H
#define PLAYERBOTS_TOFUGANKSTRATEGY_H

#include "AttackAction.h"
#include "NewRpgBaseAction.h"
#include "Strategy.h"
#include "Trigger.h"

class PlayerbotAI;

class TofuGankStrategy : public Strategy
{
public:
    TofuGankStrategy(PlayerbotAI* botAI) : Strategy(botAI) {}

    std::string const getName() override { return "tofu gank"; }
    void InitTriggers(std::vector<TriggerNode*>& triggers) override;
};

class TofuGankHuntTrigger : public Trigger
{
public:
    TofuGankHuntTrigger(PlayerbotAI* botAI) : Trigger(botAI, "tofu gank hunt") {}

    bool IsActive() override;
};

class TofuGankFleeTrigger : public Trigger
{
public:
    TofuGankFleeTrigger(PlayerbotAI* botAI) : Trigger(botAI, "tofu gank flee") {}

    bool IsActive() override;
};

class TofuGankHuntAction : public AttackAction
{
public:
    TofuGankHuntAction(PlayerbotAI* botAI) : AttackAction(botAI, "tofu gank hunt") {}

    bool Execute(Event event) override;
    bool isUseful() override;

private:
    bool HuntAsAlt();

    ObjectGuid _victim;
    uint32 _nextScan = 0;
};

class TofuGankRideAction : public NewRpgBaseAction
{
public:
    TofuGankRideAction(PlayerbotAI* botAI) : NewRpgBaseAction(botAI, "tofu gank ride") {}

    bool Execute(Event event) override;
    bool isUseful() override;

private:
    ObjectGuid _victim;
    WorldPosition _destination;
    WorldPosition _last;    // where the bot was at the last step
    WorldPosition _anchor;  // where it was when it last got away from a spot
    float _nearest = 0.0f;  // the closest it has been to _destination
    uint32 _progressAt = 0;
    uint32 _anchorAt = 0;
    uint32 _lastRide = 0;
};

#endif
