/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#ifndef PLAYERBOTS_FORMATIONS_H
#define PLAYERBOTS_FORMATIONS_H

#include "Action.h"
#include "NamedObjectContext.h"
#include "PlayerbotAIConfig.h"
#include "TravelMgr.h"

class Player;
class PlayerbotAI;
class Unit;

class Formation : public AiNamedObject
{
public:
    Formation(PlayerbotAI* botAI, std::string const name) : AiNamedObject(botAI, name) {}
    virtual ~Formation() = default;
    virtual std::string const GetTargetName() { return ""; }
    virtual WorldLocation GetLocation() { return NullLocation; }
    virtual float GetMaxDistance() { return sPlayerbotAIConfig.FollowDistance; }
    // Tofu: true when the formation moves the bot with the core's continuous follow (MoveFollow) instead of walking it to GetLocation; fills the unit to follow, the range, and the angle from that unit's facing.
    virtual bool TofuFollowParams(Unit*& /*target*/, float& /*range*/, float& /*angle*/) { return false; }
    // Tofu: true while the formation wants the bot to stand where it is until it gives another place, so a core follow left running by another formation has to end.
    virtual bool TofuStandsStill() { return false; }
    // Tofu: the distance the player picked, close (false) or wide; every shape has both.
    bool TofuIsWide() const { return tofuWide; }
    void TofuSetWide(bool wide) { tofuWide = wide; }
    static WorldLocation NullLocation;
    static bool IsNullLocation(WorldLocation const& loc);

protected:
    float GetFollowAngle();

    // Tofu: spacing (Playerbots.FormationSpacing, else FollowDistance) times the mounted scale while the master or the bot rides.
    float GetSpacing();
    float GetMountScale();
    // Tofu: the gap in formations made of rows: the spacing, or 8 yards at the wide distance.
    float GetRowSpacing();
    // Tofu: the factor for the other shapes: 1 close, 2 wide.
    float GetWideScale() { return tofuWide ? 2.0f : 1.0f; }
    // Tofu: slot tolerance for the slotted formations: 0 while the bot is within three quarters of the spacing of its master, else half the spacing.
    float GetSlotMaxDistance();
    // Tofu: the bot's angle in the fan behind its master (absolute), and the number of slots in the fan.
    float GetFanAngle(uint32& slotCount);
    // Tofu: the master's followers in a fixed order: living group members on the bot's map other than the master, in group order; without a group, the master's bots.
    std::vector<Player*> GetFollowers();
    // Tofu: the same followers ordered tanks, off-tanks, melee, ranged, off-healers, healers.
    std::vector<Player*> GetFollowersByRole();

private:
    bool tofuWide = false;
};

class FollowFormation : public Formation
{
public:
    FollowFormation(PlayerbotAI* botAI, std::string const name) : Formation(botAI, name) {}
};

class MoveFormation : public Formation
{
public:
    MoveFormation(PlayerbotAI* botAI, std::string const name) : Formation(botAI, name) {}

protected:
    WorldLocation MoveLine(std::vector<Player*> line, float diff, float cx, float cy, float cz, float orientation,
                           float range);
    WorldLocation MoveSingleLine(std::vector<Player*> line, float diff, float cx, float cy, float cz, float orientation,
                                 float range);
    // Tofu: the bot's slot in rows of at most perRow, centred on (cx, cy) across the master's facing. With masterGap the first row leaves the middle free for the master (bots at 1, 2, ... spacings to each side, perRow - 1 of them) and its overflow rows follow it. firstDepth and depthStep are in spacings, positive behind the master. Replaces MoveLine and MoveSingleLine, which are unused since.
    WorldLocation TofuRowLocation(std::vector<Player*> const& members, bool masterGap, uint32 perRow, float cx, float cy,
                                  float cz, float orientation, float spacing, float firstDepth, float depthStep);
    // Tofu: the point side yards to the master's right (negative: left) and depth yards behind him (negative: in front), on his facing, corrected for collision.
    WorldLocation TofuOffsetLocation(float side, float depth);
    // Tofu: (lx, ly, lz) on the bot's map, pulled back to the master's side of any wall between them.
    WorldLocation TofuCollide(float lx, float ly, float lz);
};

class MoveAheadFormation : public MoveFormation
{
public:
    MoveAheadFormation(PlayerbotAI* botAI, std::string const name) : MoveFormation(botAI, name) {}

    WorldLocation GetLocation() override;
    virtual WorldLocation GetLocationInternal() { return NullLocation; }
};

class FormationValue : public ManualSetValue<Formation*>
{
public:
    FormationValue(PlayerbotAI* botAI);
    ~FormationValue();

    std::string const Save() override;
    bool Load(std::string const value) override;
};

class SetFormationAction : public Action
{
public:
    SetFormationAction(PlayerbotAI* botAI) : Action(botAI, "set formation") {}

    bool Execute(Event event) override;
};

#endif
