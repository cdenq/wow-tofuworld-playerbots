/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "Formations.h"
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

// Tofu: a unit on a mount, in travel or flight form, or in a vehicle (vehicles are at least as long as mounts, so they get the mounted spacing and camera gap).
static bool TofuIsRiding(Unit* unit)
{
    if (!unit)
        return false;

    if (unit->IsMounted() || unit->GetVehicle())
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

std::vector<Player*> Formation::GetFollowers()
{
    std::vector<Player*> followers;
    Player* master = GetMaster();
    if (Group* group = bot->GetGroup())
    {
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (!member || member == master || !member->IsAlive() || member->GetMapId() != bot->GetMapId())
                continue;

            followers.push_back(member);
        }
    }
    else if (master)
    {
        PlayerbotMgr* masterBotMgr = GET_PLAYERBOT_MGR(master);
        if (masterBotMgr && !GET_PLAYERBOT_AI(master))
            for (auto it = masterBotMgr->GetPlayerBotsBegin(); it != masterBotMgr->GetPlayerBotsEnd(); ++it)
                followers.push_back(it->second);
    }

    return followers;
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

// Tofu: every follower stands on the one spot a lone follower would take, so the bots overlap: the core's continuous follow of the master (as the melee formation, but one shared angle), straight behind him at FollowDistance on foot and at the mounted spacing while he or the bot rides; the core adds the bot's own combat reach. The bots move with him like pets instead of walking to a point once he stops.
class SingleFollowFormation : public MoveFormation
{
public:
    SingleFollowFormation(PlayerbotAI* botAI) : MoveFormation(botAI, "single") {}

    bool TofuFollowParams(Unit*& target, float& range, float& angle) override
    {
        Player* master = GetMaster();
        if (!ValidateTargetContext(master, bot))
            return false;

        target = master;
        range = GetRange(master);
        angle = static_cast<float>(M_PI);
        return true;
    }

    // The spot the follow holds, for the follow distance check, the take-off and vehicle follows, and spell offsets.
    WorldLocation GetLocation() override
    {
        Player* master = GetMaster();
        if (!ValidateTargetContext(master, bot))
            return Formation::NullLocation;

        return TofuOffsetLocation(0.0f, GetRange(master) + bot->GetCombatReach());
    }

    float GetMaxDistance() override { return GetSlotMaxDistance(); }

private:
    float GetRange(Player* master)
    {
        return (TofuIsRiding(master) || TofuIsRiding(bot)) ? GetSpacing() : sPlayerbotAIConfig.FollowDistance;
    }
};

class QueueFormation : public MoveAheadFormation
{
public:
    QueueFormation(PlayerbotAI* botAI) : MoveAheadFormation(botAI, "queue") {}

    // Tofu: single file straight behind the master, the n-th follower n spacings back; before, each bot followed the one ahead of it at FollowDistance and the stock full-circle follow angle, so the file curled.
    WorldLocation GetLocationInternal() override
    {
        if (!GetMaster())
            return Formation::NullLocation;

        std::vector<Player*> followers = GetFollowers();
        auto it = std::find(followers.begin(), followers.end(), bot);
        if (it == followers.end())
            return Formation::NullLocation;

        float const index = static_cast<float>(std::distance(followers.begin(), it));
        return TofuOffsetLocation(0.0f, (index + 1.0f) * GetSpacing());
    }

    float GetMaxDistance() override { return GetSlotMaxDistance(); }  // Tofu
};

// Tofu: a V with the master at its point: followers ordered tanks, melee, ranged, healers alternate left and right, the n-th pair n spacings back and n spacings out, so the line straight behind the master stays free. Replaces the stock role-row arrow (Arrow.cpp, removed; its rows are the ranks formation).
class ArrowFormation : public MoveAheadFormation
{
public:
    ArrowFormation(PlayerbotAI* botAI) : MoveAheadFormation(botAI, "arrow") {}

    WorldLocation GetLocationInternal() override
    {
        if (!GetMaster())
            return Formation::NullLocation;

        std::vector<Player*> followers = GetFollowers();
        std::stable_sort(followers.begin(), followers.end(),
                         [](Player* a, Player* b) { return RoleOrder(a) < RoleOrder(b); });
        auto it = std::find(followers.begin(), followers.end(), bot);
        if (it == followers.end())
            return Formation::NullLocation;

        uint32 const index = std::distance(followers.begin(), it);
        float const step = static_cast<float>(index / 2 + 1);
        float const spacing = GetSpacing();
        float const side = (index % 2 == 0 ? -1.0f : 1.0f) * step * spacing;
        return TofuOffsetLocation(side, step * spacing);
    }

    float GetMaxDistance() override { return GetSlotMaxDistance(); }

private:
    static uint32 RoleOrder(Player* player)
    {
        if (PlayerbotAI::IsTank(player))
            return 0;
        if (PlayerbotAI::IsHeal(player))
            return 3;
        if (PlayerbotAI::IsRanged(player))
            return 2;
        return 1;
    }
};

// Tofu: rows by role: the tanks in the master's row with his spot free in the middle, then the melee one spacing behind, then the ranged and the healers; each row centred, at most five per row, overflow rows behind their own.
class RanksFormation : public MoveAheadFormation
{
public:
    RanksFormation(PlayerbotAI* botAI) : MoveAheadFormation(botAI, "ranks") {}

    WorldLocation GetLocationInternal() override
    {
        Player* master = GetMaster();
        if (!master)
            return Formation::NullLocation;

        std::vector<Player*> tanks;
        std::vector<Player*> melee;
        std::vector<Player*> back;
        for (Player* member : GetFollowers())
        {
            if (PlayerbotAI::IsTank(member))
                tanks.push_back(member);
            else if (PlayerbotAI::IsHeal(member) || PlayerbotAI::IsRanged(member))
                back.push_back(member);
            else
                melee.push_back(member);
        }

        uint32 constexpr PER_ROW = 5;
        uint32 const tankOverflow = tanks.size() > PER_ROW - 1 ? tanks.size() - (PER_ROW - 1) : 0;
        uint32 const tankRows = 1 + (tankOverflow + PER_ROW - 1) / PER_ROW;
        uint32 const meleeRows = (melee.size() + PER_ROW - 1) / PER_ROW;
        float const spacing = GetSpacing();
        float const x = master->GetPositionX();
        float const y = master->GetPositionY();
        float const z = master->GetPositionZ();
        float const o = master->GetOrientation();

        if (std::find(tanks.begin(), tanks.end(), bot) != tanks.end())
            return TofuRowLocation(tanks, true, PER_ROW, x, y, z, o, spacing, 0.0f, 1.0f);

        if (std::find(melee.begin(), melee.end(), bot) != melee.end())
            return TofuRowLocation(melee, false, PER_ROW, x, y, z, o, spacing, static_cast<float>(tankRows), 1.0f);

        return TofuRowLocation(back, false, PER_ROW, x, y, z, o, spacing, static_cast<float>(tankRows + meleeRows),
                               1.0f);
    }

    float GetMaxDistance() override { return GetSlotMaxDistance(); }
};

class NearFormation : public MoveAheadFormation
{
public:
    NearFormation(PlayerbotAI* botAI) : MoveAheadFormation(botAI, "near") {}

    // Tofu: a slot in the fan behind the master (GetFanAngle), always two spacings out: more bots stand closer together on the arc, they never widen it; before, a ring at FollowDistance starting 22.5 degrees from the master's facing, so end slots stood in front of him.
    WorldLocation GetLocationInternal() override
    {
        Player* master = GetMaster();
        Map* map = nullptr;
        if (!ValidateTargetContext(master, bot, map))
            return Formation::NullLocation;

        uint32 slots = 1;
        float angle = GetFanAngle(slots);
        float const range = 2.0f * GetSpacing();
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

        float range = GetSpacing();  // Tofu: melee at the formation spacing (was 2 yards, which stacked mounted bots)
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

// Tofu: every bot in one row through the master across his facing, alternating left and right outward from him, with no second row however many bots there are; the gap between bots shrinks as the row grows so it stays as wide as a four-bot row (two spacings each side), down to 0.4 x spacing, after which the row grows again.
class HorizontalLineFormation : public MoveAheadFormation
{
public:
    HorizontalLineFormation(PlayerbotAI* botAI) : MoveAheadFormation(botAI, "row") {}

    WorldLocation GetLocationInternal() override
    {
        Player* master = GetMaster();
        if (!master)
            return Formation::NullLocation;

        std::vector<Player*> followers = GetFollowers();
        uint32 const perRow = static_cast<uint32>(followers.size()) + 1;
        float const gap = GetGap(followers.size());
        return TofuRowLocation(followers, true, perRow, master->GetPositionX(), master->GetPositionY(),
                               master->GetPositionZ(), master->GetOrientation(), gap, 0.0f, 1.0f);
    }

    // Tofu: half a gap of tolerance, and none while the bot is within half a gap of the master, so the close neighbours of a squeezed row hold still instead of tripping the 0.75 x spacing guard of GetSlotMaxDistance.
    float GetMaxDistance() override
    {
        float const gap = GetGap(GetFollowers().size());
        Player* master = GetMaster();
        if (ValidateTargetContext(master, bot) && bot->GetExactDist2d(master) < 0.5f * gap)
            return 0.0f;

        return 0.5f * gap;
    }

private:
    float GetGap(size_t count)
    {
        float const spacing = GetSpacing();
        uint32 const perSide = static_cast<uint32>((count + 1) / 2);
        if (perSide <= 2)
            return spacing;

        return std::max(0.4f * spacing, spacing * 2.0f / static_cast<float>(perSide));
    }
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

// Tofu: the near fan, always four spacings out however many bots there are (twice the near radius); before, a bot within FarDistance of the master stayed where it was, so switching from near changed nothing.
class FarFormation : public MoveAheadFormation
{
public:
    FarFormation(PlayerbotAI* botAI) : MoveAheadFormation(botAI, "far") {}

    WorldLocation GetLocationInternal() override
    {
        Player* master = GetMaster();
        Map* map = nullptr;
        if (!ValidateTargetContext(master, bot, map))
            return Formation::NullLocation;

        uint32 slots = 1;
        float angle = GetFanAngle(slots);
        float const range = 4.0f * GetSpacing();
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

    float GetMaxDistance() override { return GetSlotMaxDistance(); }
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
    : ManualSetValue<Formation*>(botAI, new SingleFollowFormation(botAI), "formation")  // Tofu: single is the default (was line, chaos before)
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

// Tofu: the formation is never saved, so every bot login (altbots included) starts at the default (single)
std::string const FormationValue::Save() { return "?"; }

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
    else if (formation == "chaos")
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
    else if (formation == "single" || formation == "default")  // Tofu: default is single
    {
        if (value)
            delete value;

        value = new SingleFollowFormation(botAI);
    }
    else if (formation == "line")  // Tofu: no longer the default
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
    else if (formation == "row")  // Tofu
    {
        if (value)
            delete value;

        value = new HorizontalLineFormation(botAI);
    }
    else if (formation == "ranks")  // Tofu
    {
        if (value)
            delete value;

        value = new RanksFormation(botAI);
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
            "Please set to any of:|cffffffff single (default), line, row, near, far, queue, arrow, ranks, shield, circle, chaos, melee");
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
    return TofuCollide(lx, ly, lz);
}

WorldLocation MoveFormation::TofuOffsetLocation(float side, float depth)
{
    Player* master = botAI->GetMaster();
    if (!master)
        return Formation::NullLocation;

    float const orientation = master->GetOrientation();
    float const sideAngle = orientation - static_cast<float>(M_PI) / 2.0f;
    float lx = master->GetPositionX() + std::cos(sideAngle) * side - std::cos(orientation) * depth;
    float ly = master->GetPositionY() + std::sin(sideAngle) * side - std::sin(orientation) * depth;
    float lz = master->GetPositionZ();
    return TofuCollide(lx, ly, lz);
}

WorldLocation MoveFormation::TofuCollide(float lx, float ly, float lz)
{
    Player* master = botAI->GetMaster();
    Map* map = master ? master->GetMap() : nullptr;
    if (!master || !map || map != bot->GetMap() || !master->IsInWorld() || master->IsDuringRemoveFromWorld() ||
        !bot->IsInWorld() || bot->IsDuringRemoveFromWorld())
        return WorldLocation(bot->GetMapId(), lx, ly, lz);

    map->CheckCollisionAndGetValidCoords(master, master->GetPositionX(), master->GetPositionY(), master->GetPositionZ(),
                                         lx, ly, lz);
    return WorldLocation(bot->GetMapId(), lx, ly, lz);
}
