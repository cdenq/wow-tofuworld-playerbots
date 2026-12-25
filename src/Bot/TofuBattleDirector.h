/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#ifndef PLAYERBOTS_TOFUBATTLEDIRECTOR_H
#define PLAYERBOTS_TOFUBATTLEDIRECTOR_H

struct Position;
struct WsgTeamAssignment;
class Player;

// Tofu: how other modules steer bots in a battleground without this module knowing them. With no provider set, every call answers "nothing" and the stock tactics run unchanged. The setters are called once, on the first world tick; the rest from any map thread.
namespace TofuBattleDirector
{
    // Fills in the bot's Warsong Gulch job and returns true, or returns false to leave it to the stock assignment.
    using AssignmentProvider = bool (*)(Player* bot, WsgTeamAssignment& assignment);
    // Fills in where the bot has to stand now and returns true, or returns false for the place its job leads to.
    using SpotProvider = bool (*)(Player* bot, Position& spot);
    // True for a bot that follows its player's commands in this battleground: it gets no job and counts for no quota.
    using ObeysPlayerCheck = bool (*)(Player* bot);

    void SetAssignmentProvider(AssignmentProvider provider);
    void SetSpotProvider(SpotProvider provider);
    void SetObeysPlayerCheck(ObeysPlayerCheck check);

    bool Assign(Player* bot, WsgTeamAssignment& assignment);
    bool SpotFor(Player* bot, Position& spot);
    bool ObeysPlayer(Player* bot);
}

#endif
