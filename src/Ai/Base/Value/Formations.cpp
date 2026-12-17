/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "Formations.h"
#include "Arrow.h"
#include "Event.h"
#include "Map.h"
#include "Playerbots.h"
#include "ServerFacade.h"

#include <algorithm>
#include <cmath>

WorldLocation Formation::NullLocation = WorldLocation();

bool IsSameLocation(WorldLocation const& a, WorldLocation const& b)
{
    return a.GetPositionX() == b.GetPositionX() && a.GetPositionY() == b.GetPositionY() &&
           a.GetPositionZ() == b.GetPositionZ() && a.GetMapId() == b.GetMapId();
}

bool Formation::IsNullLocation(WorldLocation const& loc) { return IsSameLocation(loc, Formation::NullLocation); }

bool ValidateTargetContext(Unit* a, Unit* b, Map*& outMap)
{
    if (!a || !b || a == b)
        return false;

    if (!a->IsInWorld() || !b->IsInWorld())
        return false;

    if (a->IsDuringRemoveFromWorld() || b->IsDuringRemoveFromWorld())
        return false;

    Map* map = a->GetMap();
    if (!map || map != b->GetMap())
        return false;

    outMap = map;

    return true;
}

bool ValidateTargetContext(Unit* a, Unit* b)
{
    Map* unused = nullptr;
    return ValidateTargetContext(a, b, unused);
}

// Tofu: a unit on a mount or in travel or flight form.
static bool TofuIsRiding(Unit* unit)
{
    if (!unit)
        return false;

    if (unit->IsMounted())
        return true;

    ShapeshiftForm const form = unit->GetShapeshiftForm();
    return form == FORM_TRAVEL || form == FORM_FLIGHT || form == FORM_FLIGHT_EPIC;
}

// Tofu: width of the gap straight behind the master that the fan leaves free while riding (40 degrees), so mounted bots stay out of the camera's line.
static constexpr float TOFU_CAMERA_GAP = static_cast<float>(M_PI) * 2.0f / 9.0f;

float Formation::GetMountScale()
{
    Player* master = GetMaster();
    if (TofuIsRiding(master) || TofuIsRiding(bot))
        return sPlayerbotAIConfig.FormationMountedScale;

    return 1.0f;
}

float Formation::GetSpacing()
{
    float const base = sPlayerbotAIConfig.FormationSpacing > 0.0f ? sPlayerbotAIConfig.FormationSpacing
                                                                   : sPlayerbotAIConfig.FollowDistance;
    return base * GetMountScale();
}

float Formation::GetSlotMaxDistance()
{
    float const spacing = GetSpacing();
    Player* master = GetMaster();
    if (ValidateTargetContext(master, bot) && bot->GetExactDist2d(master) < 0.75f * spacing)
        return 0.0f;

    return 0.5f * spacing;
}

float Formation::GetFanAngle(uint32& slotCount)
{
    Player* master = GetMaster();
    Group* group = bot->GetGroup();
    std::vector<Player*> roster;

    if (group)
    {
        // Same order as GetFollowAngle: tanks at the two ends, DPS and healers in the middle.
        bool left = true;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (!member || !member->IsAlive() || bot->GetMapId() != member->GetMapId() || member == master)
                continue;

            if (PlayerbotAI::IsTank(member))
            {
                if (left)
                    roster.push_back(member);
                else
                    roster.insert(roster.begin(), member);

                left = !left;
            }
            else
                roster.insert(roster.begin() + roster.size() / 2, member);
        }
    }
    else if (master)
    {
        PlayerbotMgr* masterBotMgr = GET_PLAYERBOT_MGR(master);
        if (masterBotMgr && !GET_PLAYERBOT_AI(master))
            for (auto it = masterBotMgr->GetPlayerBotsBegin(); it != masterBotMgr->GetPlayerBotsEnd(); ++it)
                roster.push_back(it->second);
    }

    slotCount = std::max<uint32>(1, roster.size());
    uint32 index = 0;
    auto it = std::find(roster.begin(), roster.end(), bot);
    if (it != roster.end())
        index = std::distance(roster.begin(), it);

    float const facing = master ? master->GetOrientation() : bot->GetOrientation();
    float const gap = (master && (TofuIsRiding(master) || TofuIsRiding(bot))) ? TOFU_CAMERA_GAP : 0.0f;
    float const usable = static_cast<float>(M_PI) - gap;
    float const wing = usable / 2.0f;
    float const along = usable * (index + 0.5f) / slotCount;
    float const relative = along < wing ? static_cast<float>(M_PI) / 2.0f + along
                                        : static_cast<float>(M_PI) / 2.0f + along + gap;
    return Position::NormalizeOrientation(facing + relative);
}

float Formation::GetFanRadius(uint32 slotCount)
{
    float const spacing = GetSpacing();
    Player* master = GetMaster();
    float const gap = (master && (TofuIsRiding(master) || TofuIsRiding(bot))) ? TOFU_CAMERA_GAP : 0.0f;
    float const usable = static_cast<float>(M_PI) - gap;
    return std::max(spacing, spacing * slotCount / usable);
}

WorldLocation MoveAheadFormation::GetLocation()
{
    Player* master = GetMaster();
    if (!ValidateTargetContext(master, bot))
        return Formation::NullLocation;

    WorldLocation loc = GetLocationInternal();
    if (Formation::IsNullLocation(loc))
        return loc;

    float x = loc.GetPositionX();
    float y = loc.GetPositionY();
    float z = loc.GetPositionZ();

    // if (master->isMoving())
    // {
    //     float ori = master->GetOrientation();
    //     float x1 = x + sPlayerbotAIConfig.TooCloseDistance * cos(ori);
    //     float y1 = y + sPlayerbotAIConfig.TooCloseDistance * sin(ori);
    //     float ground = map->GetHeight(x1, y1, z);
    //     if (ground > INVALID_HEIGHT)
    //     {
    //         x = x1;
    //         y = y1;
    //     }
    // }

    // float ground = map->GetHeight(x, y, z);
    // if (ground <= INVALID_HEIGHT)
    //     return Formation::NullLocation;

    // z += CONTACT_DISTANCE;
    // bot->UpdateAllowedPositionZ(x, y, z);
    return WorldLocation(master->GetMapId(), x, y, z);
}

class MeleeFormation : public FollowFormation
{
public:
    MeleeFormation(PlayerbotAI* botAI) : FollowFormation(botAI, "melee") {}

    std::string const GetTargetName() override { return "group leader"; }
};

class QueueFormation : public FollowFormation
{
public:
    QueueFormation(PlayerbotAI* botAI) : FollowFormation(botAI, "queue") {}

    std::string const GetTargetName() override { return "line target"; }
};

class NearFormation : public MoveAheadFormation
{
public:
    NearFormation(PlayerbotAI* botAI) : MoveAheadFormation(botAI, "near") {}

    // Tofu: a slot in the fan behind the master (GetFanAngle), at a radius that keeps neighbours a spacing apart; before, a ring at FollowDistance starting 22.5 degrees from the master's facing, so end slots stood in front of him.
    WorldLocation GetLocationInternal() override
    {
        Player* master = GetMaster();
        Map* map = nullptr;
        if (!ValidateTargetContext(master, bot, map))
            return Formation::NullLocation;

        uint32 slots = 1;
        float angle = GetFanAngle(slots);
        float range = GetFanRadius(slots);
        float x = master->GetPositionX() + cos(angle) * range;
        float y = master->GetPositionY() + sin(angle) * range;
        float z = master->GetPositionZ() + master->GetHoverHeight();
        if (!map->CheckCollisionAndGetValidCoords(master, master->GetPositionX(), master->GetPositionY(),
                                                  master->GetPositionZ(), x, y, z))
        {
            x = master->GetPositionX() + cos(angle) * range;
            y = master->GetPositionY() + sin(angle) * range;
            z = master->GetPositionZ() + master->GetHoverHeight();
            master->UpdateAllowedPositionZ(x, y, z);
        }
        return WorldLocation(master->GetMapId(), x, y, z);
    }

    float GetMaxDistance() override { return GetSlotMaxDistance(); }  // Tofu
};

class ChaosFormation : public MoveAheadFormation
{
public:
    ChaosFormation(PlayerbotAI* botAI) : MoveAheadFormation(botAI, "chaos"), lastChangeTime(0) {}

    // Tofu: the near slot (fan behind the master) plus the random offset, kept at least one spacing from the master.
    WorldLocation GetLocationInternal() override
    {
        Player* master = GetMaster();
        Map* map = nullptr;
        if (!ValidateTargetContext(master, bot, map))
            return Formation::NullLocation;

        uint32 slots = 1;
        float angle = GetFanAngle(slots);
        float range = GetFanRadius(slots);
        float const spacing = GetSpacing();

        time_t now = time(nullptr);
        if (!lastChangeTime || now - lastChangeTime >= 3)
        {
            lastChangeTime = now;

            dx = (urand(0, 10) / 10.0f - 0.5f) * sPlayerbotAIConfig.TooCloseDistance;
            dy = (urand(0, 10) / 10.0f - 0.5f) * sPlayerbotAIConfig.TooCloseDistance;
        }

        float ox = std::cos(angle) * range + dx;
        float oy = std::sin(angle) * range + dy;
        float od = std::sqrt(ox * ox + oy * oy);
        if (od < spacing)
        {
            if (od < 0.01f)
            {
                ox = std::cos(angle) * spacing;
                oy = std::sin(angle) * spacing;
            }
            else
            {
                ox *= spacing / od;
                oy *= spacing / od;
            }
        }

        float x = master->GetPositionX() + ox;
        float y = master->GetPositionY() + oy;
        float z = master->GetPositionZ() + master->GetHoverHeight();

        if (!map->CheckCollisionAndGetValidCoords(master, master->GetPositionX(), master->GetPositionY(),
                                                  master->GetPositionZ(), x, y, z))
        {
            // Recompute a clean fallback and clamp Z
            x = master->GetPositionX() + ox;
            y = master->GetPositionY() + oy;
            z = master->GetPositionZ() + master->GetHoverHeight();

            master->UpdateAllowedPositionZ(x, y, z);
        }

        return WorldLocation(master->GetMapId(), x, y, z);
    }

    float GetMaxDistance() override { return GetSlotMaxDistance(); }  // Tofu

private:
    time_t lastChangeTime;
    float dx = 0.f;
    float dy = 0.f;
};

class CircleFormation : public MoveFormation
{
public:
    CircleFormation(PlayerbotAI* botAI) : MoveFormation(botAI, "circle") {}

    WorldLocation GetLocation() override
    {
        Unit* target = AI_VALUE(Unit*, "current target");
        Player* master = GetMaster();

        // Fix: if no target OR target is the bot, fall back to master
        if (!target || target == bot)
            target = master;

        Map* map = nullptr;
        if (!ValidateTargetContext(master, bot, map))
            return Formation::NullLocation;

        float range = 2.0f;
        switch (bot->getClass())
        {
            case CLASS_HUNTER:
            case CLASS_MAGE:
            case CLASS_PRIEST:
            case CLASS_WARLOCK:
                range = botAI->GetRange("flee");
                break;
            case CLASS_DRUID:
                if (!PlayerbotAI::IsTank(bot))
                    range = botAI->GetRange("flee");
                break;
            case CLASS_SHAMAN:
                if (PlayerbotAI::IsHeal(bot))
                    range = botAI->GetRange("flee");
                break;
        }

        float angle = GetFollowAngle();
        float x = target->GetPositionX() + cos(angle) * range;
        float y = target->GetPositionY() + sin(angle) * range;
        float z = target->GetPositionZ();

        if (!map->CheckCollisionAndGetValidCoords(target, target->GetPositionX(), target->GetPositionY(),
                                                  target->GetPositionZ(), x, y, z))
        {
            x = target->GetPositionX() + cos(angle) * range;
            y = target->GetPositionY() + sin(angle) * range;
            z = target->GetPositionZ();
            target->UpdateAllowedPositionZ(x, y, z);
        }

        return WorldLocation(bot->GetMapId(), x, y, z);
    }
};

class LineFormation : public MoveAheadFormation
{
public:
    LineFormation(PlayerbotAI* botAI) : MoveAheadFormation(botAI, "line") {}

    // Tofu: a row through the master across his facing with the middle left free for him (two bots each side), more rows of five behind him; before, a bot's slot was the master's own spot when the group had an even number of members, and extra rows went in front of him.
    WorldLocation GetLocationInternal() override
    {
        Group* group = bot->GetGroup();
        if (!group)
            return Formation::NullLocation;

        Player* master = GetMaster();
        if (!master)
            return Formation::NullLocation;

        std::vector<Player*> players;
        players.reserve(group->GetMembersCount());

        for (GroupReference* gref = group->GetFirstMember(); gref; gref = gref->next())
        {
            Player* member = gref->GetSource();
            if (!member || member == master)
                continue;

            players.push_back(member);
        }

        return TofuRowLocation(players, true, 5, master->GetPositionX(), master->GetPositionY(), master->GetPositionZ(),
                               master->GetOrientation(), GetSpacing(), 0.0f, 1.0f);
    }

    float GetMaxDistance() override { return GetSlotMaxDistance(); }  // Tofu
};

class ShieldFormation : public MoveFormation
{
public:
    ShieldFormation(PlayerbotAI* botAI) : MoveFormation(botAI, "shield") {}

    // Tofu: the master's row (tanks when he tanks, else everyone else) runs through him with the middle free; the other row is one spacing in front (tanks) or behind (the rest), centred, overflow rows of five further out; before, an even tank row was pushed sideways by half of TooCloseDistance and overflow rows went in front.
    WorldLocation GetLocation() override
    {
        Group* group = bot->GetGroup();
        if (!group)
            return Formation::NullLocation;

        Player* master = GetMaster();
        if (!master)
            return Formation::NullLocation;

        float const spacing = GetSpacing();
        float x = master->GetPositionX();
        float y = master->GetPositionY();
        float z = master->GetPositionZ();
        float orientation = master->GetOrientation();

        std::vector<Player*> tanks;
        std::vector<Player*> dps;

        for (GroupReference* gref = group->GetFirstMember(); gref; gref = gref->next())
        {
            Player* member = gref->GetSource();
            if (!member || member == master)
                continue;

            if (PlayerbotAI::IsTank(member))
                tanks.push_back(member);
            else
                dps.push_back(member);
        }

        bool const masterTank = PlayerbotAI::IsTank(master);
        if (PlayerbotAI::IsTank(bot))
            return masterTank ? TofuRowLocation(tanks, true, 5, x, y, z, orientation, spacing, 0.0f, -1.0f)
                              : TofuRowLocation(tanks, false, 5, x, y, z, orientation, spacing, -1.0f, -1.0f);

        return masterTank ? TofuRowLocation(dps, false, 5, x, y, z, orientation, spacing, 1.0f, 1.0f)
                          : TofuRowLocation(dps, true, 5, x, y, z, orientation, spacing, 0.0f, 1.0f);
    }

    float GetMaxDistance() override { return GetSlotMaxDistance(); }  // Tofu
};

class FarFormation : public FollowFormation
{
public:
    FarFormation(PlayerbotAI* botAI) : FollowFormation(botAI, "far") {}

    WorldLocation GetLocation() override
    {
        Player* master = GetMaster();
        Map* map = nullptr;
        if (!ValidateTargetContext(master, bot, map))
            return Formation::NullLocation;

        float range = sPlayerbotAIConfig.FarDistance;
        float followRange = sPlayerbotAIConfig.FollowDistance;

        if (ServerFacade::instance().GetDistance2d(bot, master) <= range)
            return Formation::NullLocation;

        float angleToBot = master->GetAngle(bot);
        float followAngle = GetFollowAngle();

        float x = master->GetPositionX() + cos(angleToBot) * range + cos(followAngle) * followRange;
        float y = master->GetPositionY() + sin(angleToBot) * range + sin(followAngle) * followRange;
        float z = master->GetPositionZ();

        float ground = master->GetMapHeight(x, y, z + 30.0f);
        if (ground <= INVALID_HEIGHT)
        {
            float minDist = 0.f;
            float minX = 0.f, minY = 0.f;

            for (float a = 0.0f; a <= 2 * M_PI; a += M_PI / 16.0f)
            {
                float tx = master->GetPositionX() + cos(a) * range + cos(followAngle) * followRange;
                float ty = master->GetPositionY() + sin(a) * range + sin(followAngle) * followRange;

                float dist = ServerFacade::instance().GetDistance2d(bot, tx, ty);
                float tg = master->GetMapHeight(tx, ty, z + 30.0f);

                if (tg > INVALID_HEIGHT && (!minDist || dist < minDist))
                {
                    minDist = dist;
                    minX = tx;
                    minY = ty;
                }
            }

            if (!minDist)
                return Formation::NullLocation;

            float lz = z;
            if (!map->CheckCollisionAndGetValidCoords(master, master->GetPositionX(), master->GetPositionY(),
                                                      master->GetPositionZ(), minX, minY, lz))
            {
                lz = z + master->GetHoverHeight();
                master->UpdateAllowedPositionZ(minX, minY, lz);
            }

            return WorldLocation(bot->GetMapId(), minX, minY, lz);
        }

        if (!map->CheckCollisionAndGetValidCoords(master, master->GetPositionX(), master->GetPositionY(),
                                                  master->GetPositionZ(), x, y, z))
        {
            x = master->GetPositionX() + cos(angleToBot) * range + cos(followAngle) * followRange;
            y = master->GetPositionY() + sin(angleToBot) * range + sin(followAngle) * followRange;
            z = master->GetPositionZ() + master->GetHoverHeight();
            master->UpdateAllowedPositionZ(x, y, z);
        }

        return WorldLocation(bot->GetMapId(), x, y, z);
    }
};

float Formation::GetFollowAngle()
{
    Player* master = GetMaster();
    Group* group = bot->GetGroup();

    // If there's no master and no group
    if (!master && !group)
        return 0.0f;

    uint32 index = 1;
    uint32 total = 1;

    std::vector<Player*> roster;

    if (group)
    {
        bool left = true;  // Used for alternating tanks' positions

        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();

            // Skip invalid, dead, or out-of-map members
            if (!member || !member->IsAlive() || bot->GetMapId() != member->GetMapId())
                continue;

            // Skip the master
            if (member == master)
                continue;

            // Put DPS in the middle
            if (!PlayerbotAI::IsTank(member) && !PlayerbotAI::IsHeal(member))
            {
                roster.insert(roster.begin() + roster.size() / 2, member);
            }

            // Put Healers in the middle
            else if (PlayerbotAI::IsHeal(member))
            {
                roster.insert(roster.begin() + roster.size() / 2, member);
            }

            // Handle tanks (alternate between front and back)
            else if (PlayerbotAI::IsTank(member))
            {
                if (left)
                    roster.push_back(member);  // Place tank at the back
                else
                    roster.insert(roster.begin(), member);  // Place tank at the front

                left = !left;  // Alternate for the next tank
            }

            total++;
        }
    }
    else if (master)
    {
        // If the bot is following a master, look up the bot's position in the master's list
        PlayerbotMgr* masterBotMgr = GET_PLAYERBOT_MGR(master);
        if (masterBotMgr && !GET_PLAYERBOT_AI(master))
        {
            for (auto it = masterBotMgr->GetPlayerBotsBegin(); it != masterBotMgr->GetPlayerBotsEnd(); ++it)
            {
                if (it->second == bot)
                {
                    index = total;  // Found bot in master's list, set the index
                    break;
                }
                ++total;
            }
        }
    }

    // Find the bot's position in the roster
    auto it = std::find(roster.begin(), roster.end(), bot);
    if (it != roster.end())
    {
        index = std::distance(roster.begin(), it) + 1;  // Find bot's index in the roster
    }

    // Return
    float start = (master ? master->GetOrientation() : 0.0f);
    return start + (0.125f + 1.75f * index / total + (total == 2 ? 0.125f : 0.0f)) * M_PI;
}

FormationValue::FormationValue(PlayerbotAI* botAI)
    : ManualSetValue<Formation*>(botAI, new ChaosFormation(botAI), "formation")
{
}

FormationValue::~FormationValue()
{
    if (value)
    {
        delete value;
        value = nullptr;
    }
}

std::string const FormationValue::Save() { return value ? value->getName() : "?"; }

bool FormationValue::Load(std::string const formation)
{
    if (formation == "melee")
    {
        if (value)
            delete value;

        value = new MeleeFormation(botAI);
    }
    else if (formation == "queue")
    {
        if (value)
            delete value;

        value = new QueueFormation(botAI);
    }
    else if (formation == "chaos" || formation == "default")
    {
        if (value)
            delete value;

        value = new ChaosFormation(botAI);
    }
    else if (formation == "circle")
    {
        if (value)
            delete value;

        value = new CircleFormation(botAI);
    }
    else if (formation == "line")
    {
        if (value)
            delete value;

        value = new LineFormation(botAI);
    }
    else if (formation == "shield")
    {
        if (value)
            delete value;

        value = new ShieldFormation(botAI);
    }
    else if (formation == "arrow")
    {
        if (value)
            delete value;

        value = new ArrowFormation(botAI);
    }
    else if (formation == "near")
    {
        if (value)
            delete value;

        value = new NearFormation(botAI);
    }
    else if (formation == "far")
    {
        if (value)
            delete value;

        value = new FarFormation(botAI);
    }
    else
        return false;

    return true;
}

bool SetFormationAction::Execute(Event event)
{
    std::string const formation = event.getParam();

    FormationValue* value = (FormationValue*)context->GetValue<Formation*>("formation");
    if (formation == "?" || formation.empty())
    {
        std::ostringstream str;
        str << "Formation: |cff00ff00" << value->Get()->getName();
        botAI->TellMaster(str);
        return true;
    }

    if (formation == "show")
    {
        WorldLocation loc = value->Get()->GetLocation();
        if (!Formation::IsNullLocation(loc))
            botAI->Ping(loc.GetPositionX(), loc.GetPositionY());

        return true;
    }

    if (!value->Load(formation))
    {
        std::ostringstream str;
        str << "Invalid formation: |cffff0000" << formation;
        botAI->TellMaster(str);
        botAI->TellMaster(
            "Please set to any of:|cffffffff chaos (default), near, queue, circle, line, shield, arrow, melee, far");
        return false;
    }

    std::ostringstream str;
    str << "Formation set to: " << formation;
    botAI->TellMaster(str);
    return true;
}

WorldLocation MoveFormation::MoveLine(std::vector<Player*> line, float diff, float cx, float cy, float cz,
                                      float orientation, float range)
{
    if (line.size() < 5)
    {
        return MoveSingleLine(line, diff, cx, cy, cz, orientation, range);
    }

    uint32 lines = ceil((double)line.size() / 5.0);
    for (uint32 i = 0; i < lines; i++)
    {
        float radius = range * i;
        float x = cx + cos(orientation) * radius;
        float y = cy + sin(orientation) * radius;

        std::vector<Player*> singleLine;
        for (uint32 j = 0; j < 5 && !line.empty(); j++)
        {
            singleLine.push_back(line[line.size() - 1]);
            line.pop_back();
        }

        WorldLocation loc = MoveSingleLine(singleLine, diff, x, y, cz, orientation, range);
        if (!Formation::IsNullLocation(loc))
            return loc;
    }

    return Formation::NullLocation;
}

WorldLocation MoveFormation::MoveSingleLine(std::vector<Player*> line, float diff, float cx, float cy, float cz,
                                            float orientation, float range)
{
    float count = line.size();
    float angleLeft = orientation - M_PI / 2.0f;
    float x0 = cx + std::cos(angleLeft) * (range * std::floor(count / 2.0f) + diff);
    float y0 = cy + std::sin(angleLeft) * (range * std::floor(count / 2.0f) + diff);

    uint32 index = 0;
    for (Player* member : line)
    {
        if (member == bot)
        {
            float angleRight = orientation + M_PI / 2.0f;
            float radius = range * index;

            float lx = x0 + std::cos(angleRight) * radius;
            float ly = y0 + std::sin(angleRight) * radius;
            float lz = cz;

            Player* master = botAI->GetMaster();
            Map* map = master ? master->GetMap() : nullptr;

            // if not fully in world ignore collision corrections.
            if (!master || !map || !bot || map != bot->GetMap() || !master->IsInWorld() ||
                master->IsDuringRemoveFromWorld() || !bot->IsInWorld() || bot->IsDuringRemoveFromWorld())
            {
                return WorldLocation(bot->GetMapId(), lx, ly, lz);
            }

            // if fully loaded check collision and applies coordinate corrections if needed
            map->CheckCollisionAndGetValidCoords(master, master->GetPositionX(), master->GetPositionY(),
                                                 master->GetPositionZ(), lx, ly, lz);

            return WorldLocation(bot->GetMapId(), lx, ly, lz);
        }

        ++index;
    }

    return Formation::NullLocation;
}

WorldLocation MoveFormation::TofuRowLocation(std::vector<Player*> const& members, bool masterGap, uint32 perRow, float cx,
                                             float cy, float cz, float orientation, float spacing, float firstDepth,
                                             float depthStep)
{
    auto it = std::find(members.begin(), members.end(), bot);
    if (it == members.end() || !perRow)
        return Formation::NullLocation;

    uint32 const index = std::distance(members.begin(), it);
    uint32 const total = members.size();
    float side = 0.0f;
    float depth = firstDepth;

    uint32 const gapSlots = masterGap ? std::min(total, perRow - 1) : 0;
    if (index < gapSlots)
    {
        // Alternate sides, nearest first: -1, +1, -2, +2, ...
        side = static_cast<float>(index / 2 + 1) * (index % 2 == 0 ? -1.0f : 1.0f);
    }
    else
    {
        uint32 const rest = total - gapSlots;
        uint32 const k = index - gapSlots;
        uint32 const row = k / perRow;
        uint32 const inRow = std::min(perRow, rest - row * perRow);
        side = static_cast<float>(k % perRow) - (static_cast<float>(inRow) - 1.0f) / 2.0f;
        depth = firstDepth + depthStep * static_cast<float>(row + (masterGap ? 1 : 0));
    }

    float const sideAngle = orientation - static_cast<float>(M_PI) / 2.0f;
    float lx = cx + std::cos(sideAngle) * side * spacing - std::cos(orientation) * depth * spacing;
    float ly = cy + std::sin(sideAngle) * side * spacing - std::sin(orientation) * depth * spacing;
    float lz = cz;

    Player* master = botAI->GetMaster();
    Map* map = master ? master->GetMap() : nullptr;
    if (!master || !map || map != bot->GetMap() || !master->IsInWorld() || master->IsDuringRemoveFromWorld() ||
        !bot->IsInWorld() || bot->IsDuringRemoveFromWorld())
        return WorldLocation(bot->GetMapId(), lx, ly, lz);

    map->CheckCollisionAndGetValidCoords(master, master->GetPositionX(), master->GetPositionY(), master->GetPositionZ(),
                                         lx, ly, lz);
    return WorldLocation(bot->GetMapId(), lx, ly, lz);
}
