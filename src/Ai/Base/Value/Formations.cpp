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
#include <array>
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

static uint32 TofuRoleOrder(Player* player)
{
    if (PlayerbotAI::IsTank(player))
        return 0;
    if (PlayerbotAI::IsHeal(player))
        return 3;
    if (PlayerbotAI::IsRanged(player))
        return 2;
    return 1;
}

std::vector<Player*> Formation::GetFollowersByRole()
{
    std::vector<Player*> followers = GetFollowers();
    std::stable_sort(followers.begin(), followers.end(),
                     [](Player* a, Player* b) { return TofuRoleOrder(a) < TofuRoleOrder(b); });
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

    // Tofu: a riding bot gets off only within 10 yards of a master on foot (TOFU_CATCH_UP_DISTANCE and the riding table of mod-tofubots-adjustments), so until it is off, a place farther out is pulled in to him.
    float constexpr PULL_FROM = 7.5f;
    float constexpr PULL_TO = 6.0f;
    // A druid farther than 30 yards from a master on foot shifts to catch up (mod-tofubots-adjustments, DruidForms.TravelDistance): pulled in from such a place it would shift, get off, walk back, and shift again.
    float constexpr DRUID_STAYS_FROM = 28.0f;
    float const away = master->GetExactDist2d(loc.GetPositionX(), loc.GetPositionY());
    if (!bot->GetVehicle() && TofuIsRiding(bot) && !TofuIsRiding(master) && away > PULL_FROM &&
        (bot->getClass() != CLASS_DRUID || away < DRUID_STAYS_FROM))
    {
        float const side = master->GetAngle(loc.GetPositionX(), loc.GetPositionY());
        loc = TofuCollide(master->GetPositionX() + std::cos(side) * PULL_TO,
                          master->GetPositionY() + std::sin(side) * PULL_TO, master->GetPositionZ());
    }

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

        std::vector<Player*> followers = GetFollowersByRole();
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
};

// Tofu: rows by role, front to back: tanks, melee, then ranged and healers; the master stands in the middle of the first row of his own role, so tanks are in front of him unless he tanks. Each row centred, at most five per row, overflow rows behind their own.
class RanksFormation : public MoveAheadFormation
{
public:
    RanksFormation(PlayerbotAI* botAI) : MoveAheadFormation(botAI, "ranks") {}

    WorldLocation GetLocationInternal() override
    {
        Player* master = GetMaster();
        if (!master)
            return Formation::NullLocation;

        std::array<std::vector<Player*>, 3> ranks;
        for (Player* member : GetFollowers())
            ranks[RankOf(member)].push_back(member);

        uint32 constexpr PER_ROW = 5;
        uint32 const masterRank = RankOf(master);
        uint32 const botRank = RankOf(bot);
        uint32 row = 0;
        uint32 masterRow = 0;
        uint32 botRow = 0;
        for (uint32 rank = 0; rank < ranks.size(); ++rank)
        {
            if (rank == masterRank)
                masterRow = row;
            if (rank == botRank)
                botRow = row;

            uint32 const people = static_cast<uint32>(ranks[rank].size()) + (rank == masterRank ? 1 : 0);
            row += (people + PER_ROW - 1) / PER_ROW;
        }

        float const depth = static_cast<float>(botRow) - static_cast<float>(masterRow);
        return TofuRowLocation(ranks[botRank], botRank == masterRank, PER_ROW, master->GetPositionX(),
                               master->GetPositionY(), master->GetPositionZ(), master->GetOrientation(), GetSpacing(),
                               depth, 1.0f);
    }

    float GetMaxDistance() override { return GetSlotMaxDistance(); }

private:
    static uint32 RankOf(Player* player) { return std::min<uint32>(TofuRoleOrder(player), 2); }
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

// Tofu: one closed ring around the master for every follower, two spacings out however many there are: tanks in front, melee at the sides, ranged and healers behind; while riding, the camera gap straight behind him stays free.
class CircleFormation : public MoveAheadFormation
{
public:
    CircleFormation(PlayerbotAI* botAI) : MoveAheadFormation(botAI, "circle") {}

    WorldLocation GetLocationInternal() override
    {
        Player* master = GetMaster();
        if (!master)
            return Formation::NullLocation;

        std::vector<Player*> followers = GetFollowersByRole();
        auto it = std::find(followers.begin(), followers.end(), bot);
        if (it == followers.end())
            return Formation::NullLocation;

        // Places run from left to right over the front; the first in role order takes the middle, the next ones alternate outward.
        int32 const count = static_cast<int32>(followers.size());
        int32 const index = static_cast<int32>(std::distance(followers.begin(), it));
        int32 const outward = (index + 1) / 2;
        int32 const middle = (count - 1) / 2;
        int32 const place = index % 2 == 0 ? middle - outward : middle + outward;

        float const gap = (TofuIsRiding(master) || TofuIsRiding(bot)) ? TOFU_CAMERA_GAP : 0.0f;
        float const usable = 2.0f * static_cast<float>(M_PI) - gap;
        float const angle = usable * ((place + 0.5f) / count - 0.5f);
        float const range = GetRange();
        return TofuOffsetLocation(range * std::sin(angle), -range * std::cos(angle));
    }

    // Tofu: at most half the way to the next bot, so a crowded ring stays round.
    float GetMaxDistance() override
    {
        float const count = static_cast<float>(std::max<size_t>(1, GetFollowers().size()));
        float const half = static_cast<float>(M_PI) * GetRange() / count;
        return std::min(GetSlotMaxDistance(), std::max(0.5f, half));
    }

private:
    float GetRange() { return 2.0f * GetSpacing(); }
};

class LineFormation : public MoveAheadFormation
{
public:
    LineFormation(PlayerbotAI* botAI, std::string const name = "line") : MoveAheadFormation(botAI, name) {}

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
                               master->GetOrientation(), GetRowSpacing(), 0.0f, 1.0f);
    }

    float GetMaxDistance() override { return GetSlotMaxDistance(); }  // Tofu

protected:
    virtual float GetRowSpacing() { return GetSpacing(); }
};

// Tofu: the line rows with every bot 8 yards from the next, on foot and riding.
class GridFormation : public LineFormation
{
public:
    GridFormation(PlayerbotAI* botAI) : LineFormation(botAI, "grid") {}

protected:
    float GetRowSpacing() override { return std::max(GRID_SPACING, GetSpacing()); }

private:
    static constexpr float GRID_SPACING = 8.0f;
};

// Tofu: two groups: tanks and melee in rows of five with the master in the middle of the first one, ranged and healers in rows of five 20 yards behind him.
class SplitFormation : public MoveAheadFormation
{
public:
    SplitFormation(PlayerbotAI* botAI) : MoveAheadFormation(botAI, "split") {}

    WorldLocation GetLocationInternal() override
    {
        Player* master = GetMaster();
        if (!master)
            return Formation::NullLocation;

        std::vector<Player*> front;
        std::vector<Player*> back;
        for (Player* member : GetFollowersByRole())
            (IsBack(member) ? back : front).push_back(member);

        uint32 constexpr PER_ROW = 5;
        bool const isBack = IsBack(bot);
        float const spacing = GetSpacing();
        // The front group's rows, the master's place included, never reach the back group.
        float const frontRows = static_cast<float>((front.size() + PER_ROW) / PER_ROW);
        float const depth = isBack ? std::max(BACK_DISTANCE / spacing, frontRows + 1.0f) : 0.0f;
        return TofuRowLocation(isBack ? back : front, !isBack, PER_ROW, master->GetPositionX(), master->GetPositionY(),
                               master->GetPositionZ(), master->GetOrientation(), spacing, depth, 1.0f);
    }

    float GetMaxDistance() override { return GetSlotMaxDistance(); }

private:
    static constexpr float BACK_DISTANCE = 20.0f;

    static bool IsBack(Player* player) { return TofuRoleOrder(player) >= 2; }
};

// Tofu: every bot hangs far back: it stands still until the master is more than 25 yards away, then closes up to 20 yards on its own side of him, so he can look around, turn, and walk back toward it without moving it. In the air and in vehicles, which move with the core follow, its place is straight behind him.
class HangBackFormation : public MoveAheadFormation
{
public:
    HangBackFormation(PlayerbotAI* botAI) : MoveAheadFormation(botAI, "hangback") {}

    WorldLocation GetLocationInternal() override
    {
        Player* master = GetMaster();
        if (!ValidateTargetContext(master, bot))
            return Formation::NullLocation;

        if (!TofuStandsStill())
            return TofuOffsetLocation(0.0f, CLOSE_UP_DISTANCE);

        if (bot->GetExactDist2d(master) <= LEASH_DISTANCE)
            return WorldLocation(bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());

        float const side = master->GetAngle(bot);
        return TofuCollide(master->GetPositionX() + std::cos(side) * CLOSE_UP_DISTANCE,
                           master->GetPositionY() + std::sin(side) * CLOSE_UP_DISTANCE, master->GetPositionZ());
    }

    float GetMaxDistance() override { return TofuStandsStill() ? 1.0f : GetSlotMaxDistance(); }

    bool TofuStandsStill() override
    {
        Player* master = GetMaster();
        return !bot->GetVehicle() && !bot->IsFlying() && !(master && master->IsFlying());
    }

private:
    static constexpr float LEASH_DISTANCE = 25.0f;
    static constexpr float CLOSE_UP_DISTANCE = 20.0f;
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
    : ManualSetValue<Formation*>(botAI, new SingleFollowFormation(botAI), "formation")  // Tofu: single is the default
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
    else if (formation == "arrow")
    {
        if (value)
            delete value;

        value = new ArrowFormation(botAI);
    }
    else if (formation == "hangback")  // Tofu
    {
        if (value)
            delete value;

        value = new HangBackFormation(botAI);
    }
    else if (formation == "split")  // Tofu
    {
        if (value)
            delete value;

        value = new SplitFormation(botAI);
    }
    else if (formation == "grid")  // Tofu
    {
        if (value)
            delete value;

        value = new GridFormation(botAI);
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
            "Please set to any of:|cffffffff single (default), line, row, near, far, queue, arrow, ranks, circle, split, grid, hangback, melee");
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
