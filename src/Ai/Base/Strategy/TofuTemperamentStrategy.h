/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: the strategy "tofu temperament" of every random bot (see Bot/TofuTemperament.h), in the combat and
// non-combat engines. It does nothing for a bot without a temperament.
// - Trigger "tofu run": the bot runs from a character it is afraid of, or from a fight its nerve gave up. Action "tofu
//   run": away from the enemies, toward the nearest guard, flight master, or graveyard when that is not past them.
// - Trigger "tofu elite fight" (non-combat): a member of an elite unit joins its unit's fight, or goes back to the enemy
//   after it healed (Bot/TofuEliteFights.h). Healers follow and heal instead.
// - Trigger "tofu greet" (non-combat): a passive or defensive bot tells an enemy player nearby what to expect.

#ifndef PLAYERBOTS_TOFUTEMPERAMENTSTRATEGY_H
#define PLAYERBOTS_TOFUTEMPERAMENTSTRATEGY_H

#include "AttackAction.h"
#include "MovementActions.h"
#include "Strategy.h"
#include "Trigger.h"

class PlayerbotAI;

class TofuTemperamentStrategy : public Strategy
{
public:
    TofuTemperamentStrategy(PlayerbotAI* botAI) : Strategy(botAI) {}

    std::string const getName() override { return "tofu temperament"; }
    void InitTriggers(std::vector<TriggerNode*>& triggers) override;
};

class TofuRunTrigger : public Trigger
{
public:
    TofuRunTrigger(PlayerbotAI* botAI) : Trigger(botAI, "tofu run") {}

    bool IsActive() override;
};

class TofuGreetTrigger : public Trigger
{
public:
    TofuGreetTrigger(PlayerbotAI* botAI) : Trigger(botAI, "tofu greet", 5) {}

    bool IsActive() override;
};

class TofuRunAction : public MovementAction
{
public:
    TofuRunAction(PlayerbotAI* botAI) : MovementAction(botAI, "tofu run") {}

    bool Execute(Event event) override;

private:
    uint32 _stepUntil = 0;  // getMSTime() until which its last step takes
};

class TofuEliteFightTrigger : public Trigger
{
public:
    TofuEliteFightTrigger(PlayerbotAI* botAI) : Trigger(botAI, "tofu elite fight") {}

    bool IsActive() override;
};

class TofuEliteFightAction : public AttackAction
{
public:
    TofuEliteFightAction(PlayerbotAI* botAI) : AttackAction(botAI, "tofu elite fight") {}

    bool Execute(Event event) override;
};

class TofuGreetAction : public Action
{
public:
    TofuGreetAction(PlayerbotAI* botAI) : Action(botAI, "tofu greet") {}

    bool Execute(Event event) override;
};

#endif
