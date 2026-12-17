/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "Arrow.h"
#include "Group.h"
#include "Map.h"
#include "PlayerbotAI.h"

#include <algorithm>
#include <cmath>

WorldLocation ArrowFormation::GetLocationInternal()
{
    if (!bot->GetGroup())
        return Formation::NullLocation;

    Build();

    // Tofu: lines of up to 6 rounded up (1 + Size() / 6 counted a full line of 6 as two)
    uint32 tankLines = std::max<uint32>(1, (tanks.Size() + 5) / 6);
    uint32 meleeLines = std::max<uint32>(1, (melee.Size() + 5) / 6);
    uint32 rangedLines = std::max<uint32>(1, (ranged.Size() + 5) / 6);
    //@TODO Implement Healer Lines
    //uint32 healerLines = 1 + healers.Size() / 6;
    float offset = 0.f;

    Player* master = botAI->GetMaster();
    if (!botAI->IsSafe(master))
        return Formation::NullLocation;

    float orientation = master->GetOrientation();
    // Tofu: spacing and the row gap follow the formation spacing and the mounted scale
    float const spacing = GetSpacing();
    float const rowGap = sPlayerbotAIConfig.TooCloseDistance / 2 * GetMountScale();
    MultiLineUnitPlacer placer(orientation, spacing);

    tanks.PlaceUnits(&placer);
    tanks.Move(-cos(orientation) * offset, -sin(orientation) * offset);

    offset += tankLines * spacing + rowGap;
    melee.PlaceUnits(&placer);
    melee.Move(-cos(orientation) * offset, -sin(orientation) * offset);

    offset += meleeLines * spacing + rowGap;
    ranged.PlaceUnits(&placer);
    ranged.Move(-cos(orientation) * offset, -sin(orientation) * offset);

    offset += rangedLines * spacing;
    healers.PlaceUnits(&placer);
    healers.Move(-cos(orientation) * offset, -sin(orientation) * offset);

    if (!masterUnit || !botUnit)
        return Formation::NullLocation;

    float x = master->GetPositionX() - masterUnit->GetX() + botUnit->GetX();
    float y = master->GetPositionY() - masterUnit->GetY() + botUnit->GetY();
    float z = master->GetPositionZ() + master->GetHoverHeight();
    if (!master->GetMap()->CheckCollisionAndGetValidCoords(master, master->GetPositionX(), master->GetPositionY(),
                                                           master->GetPositionZ(), x, y, z))
    {
        x = master->GetPositionX() - masterUnit->GetX() + botUnit->GetX();
        y = master->GetPositionY() - masterUnit->GetY() + botUnit->GetY();
        z = master->GetPositionZ() + master->GetHoverHeight();
        master->UpdateAllowedPositionZ(x, y, z);
    }
    return WorldLocation(master->GetMapId(), x, y, z);
}

void ArrowFormation::Build()
{
    // Tofu: rebuild when the group roster changes (before, slots were built once, so later members got none)
    uint64 const signature = RosterSignature();
    if (built && signature == builtSignature)
        return;

    tanks.Clear();
    melee.Clear();
    ranged.Clear();
    healers.Clear();
    masterUnit = nullptr;
    botUnit = nullptr;
    builtSignature = signature;

    FillSlotsExceptMaster();
    AddMasterToSlot();

    built = true;
}

uint64 ArrowFormation::RosterSignature()
{
    uint64 signature = 1469598103934665603ULL;
    Group* group = bot->GetGroup();
    if (!group)
        return signature;

    for (GroupReference* gref = group->GetFirstMember(); gref; gref = gref->next())
    {
        Player* member = gref->GetSource();
        if (!botAI->IsSafe(member))
            continue;

        signature = (signature ^ member->GetGUID().GetCounter()) * 1099511628211ULL;
    }

    if (Player* master = botAI->GetMaster())
        signature = (signature ^ master->GetGUID().GetCounter()) * 1099511628211ULL;

    return signature;
}

FormationSlot* ArrowFormation::FindSlot(Player* member)
{
    if (PlayerbotAI::IsTank(member))
        return &tanks;
    else if (PlayerbotAI::IsHeal(member))
        return &healers;
    else if (PlayerbotAI::IsRanged(member))
        return &ranged;
    else
        return &melee;
}

void ArrowFormation::FillSlotsExceptMaster()
{
    Group* group = bot->GetGroup();
    GroupReference* gref = group->GetFirstMember();
    uint32 index = 0;
    while (gref)
    {
        Player* member = gref->GetSource();
        if (botAI->IsSafe(member))
        {
            if (member == bot)
                FindSlot(member)->AddLast(botUnit = new FormationUnit(index, false));
            else if (member != botAI->GetMaster())
                FindSlot(member)->AddLast(new FormationUnit(index, false));
            ++index;
        }
        gref = gref->next();
    }
}

void ArrowFormation::AddMasterToSlot()
{
    Group* group = bot->GetGroup();
    GroupReference* gref = group->GetFirstMember();
    uint32 index = 0;
    while (gref)
    {
        Player* member = gref->GetSource();

        if (member == botAI->GetMaster())
        {
            FindSlot(member)->InsertAtCenter(masterUnit = new FormationUnit(index, true));
            break;
        }

        gref = gref->next();
        ++index;
    }
}

void FormationSlot::PlaceUnits(UnitPlacer* placer)
{
    uint32 index = 0;
    uint32 count = units.size();
    for (FormationUnit* unit : units)
    {
        unit->SetLocation(placer->Place(unit, index, count));
        ++index;
    }
}

UnitPosition MultiLineUnitPlacer::Place(FormationUnit* unit, uint32 index, uint32 count)
{
    SingleLineUnitPlacer placer(orientation, spacing);
    if (count <= 6)
        return placer.Place(unit, index, count);

    // Tofu: each extra line one spacing further back, the last line sized to what is left (before, every line stood at the same depth and the last was sized as 6)
    uint32 lineNo = index / 6;
    uint32 indexInLine = index % 6;
    uint32 lineSize = std::min(count - lineNo * 6, uint32(6));
    UnitPosition pos = placer.Place(unit, indexInLine, lineSize);
    pos.x -= cos(orientation) * spacing * lineNo;
    pos.y -= sin(orientation) * spacing * lineNo;
    return pos;
}

UnitPosition SingleLineUnitPlacer::Place(FormationUnit* /*unit*/, uint32 index, uint32 count)
{
    float angle = orientation - M_PI / 2.0f;
    // Tofu: centred on the line ((count - 1) / 2; count / 2 shifted every line half a slot) at the formation spacing
    float x = cos(angle) * spacing * ((float)index - ((float)count - 1.0f) / 2.0f);
    float y = sin(angle) * spacing * ((float)index - ((float)count - 1.0f) / 2.0f);
    return UnitPosition(x, y);
}

void FormationSlot::Move(float dx, float dy)
{
    for (FormationUnit* unit : units)
        unit->SetLocation(unit->GetX() + dx, unit->GetY() + dy);
}

void FormationSlot::Clear()
{
    for (FormationUnit* unit : units)
        delete unit;

    units.clear();
}

FormationSlot::~FormationSlot()
{
    for (FormationUnit* unit : units)
        delete unit;

    units.clear();
}
