/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: gankers for mod-autonomous-altbots (see Bot/TofuAutonomousAlt.h, Gankers).
// Strategy "tofu gank": the module adds it to the combat and non-combat engines of a ganker while it is on a hunt.
// - Trigger "tofu gank hunt" (out of combat, health at least GANK_READY_HEALTH_PCT): action "tofu gank hunt" picks a
//   victim by TofuAutonomousAlt::FindGankVictim, rides to it, and attacks it.
// - Trigger "tofu gank flee" (combat): health below fleeHealthPct with two or more enemy players attacking. Action:
//   the Hardcore flee step ("tofu hardcore flee").

#ifndef PLAYERBOTS_TOFUGANKSTRATEGY_H
#define PLAYERBOTS_TOFUGANKSTRATEGY_H

#include "AttackAction.h"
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
    ObjectGuid _victim;
    uint32 _nextScan = 0;
};

#endif
