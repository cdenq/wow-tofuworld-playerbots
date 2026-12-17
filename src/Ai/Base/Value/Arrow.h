/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#ifndef PLAYERBOTS_ARROW_H
#define PLAYERBOTS_ARROW_H

#include "Formations.h"
#include "TravelMgr.h"

class Player;
class PlayerbotAI;

class UnitPosition
{
public:
    UnitPosition(float x, float y) : x(x), y(y) {}

    float x, y;
};

class FormationUnit
{
public:
    FormationUnit(uint32 groupIndex, bool master) : groupIndex(groupIndex), master(master), position(0, 0) {}
    FormationUnit(FormationUnit const& other) : position(other.position.x, other.position.y)
    {
        groupIndex = other.groupIndex;
        master = other.master;
    }

    uint32 GetGroupIdex() { return groupIndex; }
    void SetLocation(UnitPosition pos) { position = pos; }
    void SetLocation(float x, float y)
    {
        position.x = x;
        position.y = y;
    }
    float GetX() { return position.x; }
    float GetY() { return position.y; }

private:
    uint32 groupIndex;
    bool master;
    UnitPosition position;
};

class UnitPlacer
{
public:
    UnitPlacer() {}

    virtual UnitPosition Place(FormationUnit* unit, uint32 index, uint32 count) = 0;
};

class FormationSlot
{
public:
    FormationSlot() {}
    virtual ~FormationSlot();

    void AddLast(FormationUnit* unit) { units.push_back(unit); }
    void InsertAtCenter(FormationUnit* unit) { units.insert(units.begin() + (units.size() + 1) / 2, unit); }
    void PlaceUnits(UnitPlacer* placer);
    void Move(float dx, float dy);
    uint32 Size() const { return units.size(); }
    void Clear();  // Tofu: deletes the units, so the arrow can be rebuilt

private:
    WorldLocation center;
    std::vector<FormationUnit*> units;
};

class MultiLineUnitPlacer : public UnitPlacer
{
public:
    MultiLineUnitPlacer(float orientation, float spacing) : UnitPlacer(), orientation(orientation), spacing(spacing) {}

    UnitPosition Place(FormationUnit* unit, uint32 index, uint32 count) override;

private:
    float orientation;
    float spacing;  // Tofu: formation spacing instead of FollowDistance
};

class SingleLineUnitPlacer
{
public:
    SingleLineUnitPlacer(float orientation, float spacing) : orientation(orientation), spacing(spacing) {}

    virtual UnitPosition Place(FormationUnit* unit, uint32 index, uint32 count);

private:
    float orientation;
    float spacing;  // Tofu: formation spacing instead of FollowDistance
};

class ArrowFormation : public MoveAheadFormation
{
public:
    ArrowFormation(PlayerbotAI* botAI)
        : MoveAheadFormation(botAI, "arrow"), masterUnit(nullptr), botUnit(nullptr), built(false), builtSignature(0)
    {
    }

    WorldLocation GetLocationInternal() override;
    float GetMaxDistance() override { return GetSlotMaxDistance(); }  // Tofu

private:
    void Build();
    void FillSlotsExceptMaster();
    void AddMasterToSlot();
    FormationSlot* FindSlot(Player* member);

private:
    FormationSlot tanks;
    FormationSlot melee;
    FormationSlot ranged;
    FormationSlot healers;
    FormationUnit* masterUnit;
    FormationUnit* botUnit;
    bool built;
    uint64 builtSignature;  // Tofu: the group roster the slots were built for; a change rebuilds them
    uint64 RosterSignature();  // Tofu
};

#endif
