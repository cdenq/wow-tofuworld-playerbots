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
#include "TofuOffRoles.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <sstream>
#include <utility>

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

// Tofu: whether the formation takes its riding shape (mounted spacing, reach, and camera gap): the master rides, or the bot sits in a vehicle. A bot's own mount or form does not count beside a master on foot: its place would move twice as far out the moment it mounts or shifts to catch up.
static bool TofuRidingShape(Player* master, Player* bot)
{
    return TofuIsRiding(master) || (bot && bot->GetVehicle()) || (!master && TofuIsRiding(bot));
}

// Tofu: how far from the master the farthest place of a shape may be, close and wide (Chris, 2026-12-24); twice that in the riding shape. More bots stand closer together instead. Under the 30 yards at which a druid shifts to catch up, and inside healing range.
static constexpr float TOFU_REACH_CLOSE = 18.0f;
static constexpr float TOFU_REACH_WIDE = 26.0f;
static constexpr float TOFU_REACH_RIDING_SCALE = 2.0f;

static float TofuReach(Player* master, Player* bot, bool wide)
{
    return (wide ? TOFU_REACH_WIDE : TOFU_REACH_CLOSE) * (TofuRidingShape(master, bot) ? TOFU_REACH_RIDING_SCALE : 1.0f);
}

// Tofu: slot tolerance of a shape whose bots stand gap yards apart: as Formation::GetSlotMaxDistance, but from the gap once it is tighter than the spacing, so the inner bots of a squeezed shape hold still and neighbours do not swap places.
static float TofuGapTolerance(Player* master, Player* bot, float gap, float spacing)
{
    float const tight = std::min(gap, spacing);
    if (ValidateTargetContext(master, bot) && bot->GetExactDist2d(master) < 0.75f * tight)
        return 0.0f;

    return 0.5f * tight;
}

// Tofu: the row spacing at which rows of five, the outermost depth rows from the master, stay within reach.
static float TofuRowGap(float spacing, float depth, float reach)
{
    return std::min(spacing, reach / std::hypot(2.0f, depth));
}

// Tofu: width of the gap straight behind the master that the fan leaves free while riding (40 degrees), so mounted bots stay out of the camera's line.
static constexpr float TOFU_CAMERA_GAP = static_cast<float>(M_PI) * 2.0f / 9.0f;

float Formation::GetMountScale()
{
    Player* master = GetMaster();
    if (TofuRidingShape(master, bot))
        return sPlayerbotAIConfig.FormationMountedScale;

    return 1.0f;
}

float Formation::GetSpacing()
{
    float const base = sPlayerbotAIConfig.FormationSpacing > 0.0f ? sPlayerbotAIConfig.FormationSpacing
                                                                   : sPlayerbotAIConfig.FollowDistance;
    return base * GetMountScale();
}

float Formation::GetRowSpacing()
{
    // On foot and riding, but never tighter than the close distance.
    float constexpr WIDE_ROW_SPACING = 8.0f;
    return tofuWide ? std::max(WIDE_ROW_SPACING, GetSpacing()) : GetSpacing();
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
    float const gap = (master && TofuRidingShape(master, bot)) ? TOFU_CAMERA_GAP : 0.0f;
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

// Tofu: a player's place among the roles, front to back.
enum TofuRolePlace : uint32
{
    TOFU_PLACE_TANK,
    TOFU_PLACE_OFF_TANK,
    TOFU_PLACE_MELEE,
    TOFU_PLACE_RANGED,
    TOFU_PLACE_OFF_HEALER,
    TOFU_PLACE_HEALER
};

static uint32 TofuRoleOrder(Player* player)
{
    if (PlayerbotAI::IsTank(player))
        return TOFU_PLACE_TANK;
    if (PlayerbotAI::IsHeal(player))
        return TOFU_PLACE_HEALER;

    TofuOffRoles::OffRole const offRole = TofuOffRoles::Of(player);
    if (PlayerbotAI::IsRanged(player))
        return offRole == TofuOffRoles::OffRole::Healer ? TOFU_PLACE_OFF_HEALER : TOFU_PLACE_RANGED;

    return offRole == TofuOffRoles::OffRole::Tank ? TOFU_PLACE_OFF_TANK : TOFU_PLACE_MELEE;
}

std::vector<Player*> Formation::GetFollowersByRole()
{
    std::vector<std::pair<uint32, Player*>> placed;
    for (Player* follower : GetFollowers())
        placed.emplace_back(TofuRoleOrder(follower), follower);

    std::stable_sort(placed.begin(), placed.end(), [](auto const& a, auto const& b) { return a.first < b.first; });

    std::vector<Player*> followers;
    followers.reserve(placed.size());
    for (auto const& [place, follower] : placed)
        followers.push_back(follower);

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
    float const away = master->GetExactDist2d(loc.GetPositionX(), loc.GetPositionY());
    if (!bot->GetVehicle() && TofuIsRiding(bot) && !TofuIsRiding(master) && away > PULL_FROM)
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
        if (TofuRidingShape(master, bot))
            return GetSpacing();

        // A bot still on its mount beside a master on foot keeps the mounted distance: it stands behind him, not in a slot.
        return TofuIsRiding(bot) ? GetSpacing() * sPlayerbotAIConfig.FormationMountedScale : sPlayerbotAIConfig.FollowDistance;
    }
};

class QueueFormation : public MoveAheadFormation
{
public:
    QueueFormation(PlayerbotAI* botAI) : MoveAheadFormation(botAI, "queue") {}

    // Tofu: single file straight behind the master, the n-th follower n gaps back; before, each bot followed the one ahead of it at FollowDistance and the stock full-circle follow angle, so the file curled.
    WorldLocation GetLocationInternal() override
    {
        if (!GetMaster())
            return Formation::NullLocation;

        std::vector<Player*> followers = GetFollowers();
        auto it = std::find(followers.begin(), followers.end(), bot);
        if (it == followers.end())
            return Formation::NullLocation;

        float const index = static_cast<float>(std::distance(followers.begin(), it));
        return TofuOffsetLocation(0.0f, (index + 1.0f) * GetGap(followers.size()));
    }

    float GetMaxDistance() override { return TofuGapTolerance(GetMaster(), bot, GetGap(GetFollowers().size()), GetSpacing()); }  // Tofu

private:
    // Tofu: the last bot stands at most the reach behind the master.
    float GetGap(size_t count)
    {
        float const reach = TofuReach(GetMaster(), bot, TofuIsWide());
        return std::min(GetSpacing() * GetWideScale(), reach / static_cast<float>(std::max<size_t>(1, count)));
    }
};

// Tofu: a V with the master at its point: followers ordered tanks, melee, ranged, healers alternate left and right, the n-th pair n gaps back and n gaps out, so the line straight behind the master stays free. Replaces the stock role-row arrow (Arrow.cpp, removed; its rows are the ranks formation).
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
        float const gap = GetGap(followers.size());
        float const side = (index % 2 == 0 ? -1.0f : 1.0f) * step * gap;
        return TofuOffsetLocation(side, step * gap);
    }

    float GetMaxDistance() override { return TofuGapTolerance(GetMaster(), bot, GetGap(GetFollowers().size()), GetSpacing()); }

private:
    // The last pair stands at most the reach from the master, along the arm of the V.
    float GetGap(size_t count)
    {
        float const pairs = static_cast<float>(std::max<size_t>(1, (count + 1) / 2));
        float const reach = TofuReach(GetMaster(), bot, TofuIsWide());
        return std::min(GetSpacing() * GetWideScale(), reach / (pairs * std::sqrt(2.0f)));
    }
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

        std::array<std::vector<Player*>, 3> const ranks = GetRanks();
        uint32 const masterRank = RankOf(master);
        uint32 const botRank = RankOf(bot);
        uint32 rows = 0;
        float const depth = static_cast<float>(FirstRow(ranks, masterRank, botRank, rows)) -
                            static_cast<float>(FirstRow(ranks, masterRank, masterRank, rows));
        return TofuRowLocation(ranks[botRank], botRank == masterRank, PER_ROW, master->GetPositionX(),
                               master->GetPositionY(), master->GetPositionZ(), master->GetOrientation(),
                               GetGap(ranks, masterRank), depth, 1.0f);
    }

    float GetMaxDistance() override
    {
        Player* master = GetMaster();
        if (!master)
            return GetSlotMaxDistance();

        return TofuGapTolerance(master, bot, GetGap(GetRanks(), RankOf(master)), GetSpacing());
    }

private:
    static constexpr uint32 PER_ROW = 5;

    std::array<std::vector<Player*>, 3> GetRanks()
    {
        std::array<std::vector<Player*>, 3> ranks;
        for (Player* member : GetFollowersByRole())
            ranks[RankOf(member)].push_back(member);

        return ranks;
    }

    // The first row of a rank, counted from the front; rows is the number of rows in all.
    static uint32 FirstRow(std::array<std::vector<Player*>, 3> const& ranks, uint32 masterRank, uint32 wanted, uint32& rows)
    {
        uint32 first = 0;
        rows = 0;
        for (uint32 rank = 0; rank < ranks.size(); ++rank)
        {
            if (rank == wanted)
                first = rows;

            uint32 const people = static_cast<uint32>(ranks[rank].size()) + (rank == masterRank ? 1 : 0);
            rows += (people + PER_ROW - 1) / PER_ROW;
        }

        return first;
    }

    // The outermost row, in front or behind, stays within reach of the master.
    float GetGap(std::array<std::vector<Player*>, 3> const& ranks, uint32 masterRank)
    {
        uint32 rows = 0;
        uint32 const masterRow = FirstRow(ranks, masterRank, masterRank, rows);
        uint32 const behind = rows - 1 - masterRow;
        return TofuRowGap(GetRowSpacing(), static_cast<float>(std::max(masterRow, behind)), TofuReach(GetMaster(), bot, TofuIsWide()));
    }

    static uint32 RankOf(Player* player)
    {
        uint32 const place = TofuRoleOrder(player);
        if (place == TOFU_PLACE_TANK)
            return 0;

        return place <= TOFU_PLACE_MELEE ? 1 : 2;
    }
};

class NearFormation : public MoveAheadFormation
{
public:
    NearFormation(PlayerbotAI* botAI) : MoveAheadFormation(botAI, "near") {}

    // Tofu: a slot in the fan behind the master (GetFanAngle), always two spacings out (four when wide): more bots stand closer together on the arc, they never widen it; before, a ring at FollowDistance starting 22.5 degrees from the master's facing, so end slots stood in front of him.
    WorldLocation GetLocationInternal() override
    {
        Player* master = GetMaster();
        Map* map = nullptr;
        if (!ValidateTargetContext(master, bot, map))
            return Formation::NullLocation;

        uint32 slots = 1;
        float angle = GetFanAngle(slots);
        float const range = std::min(2.0f * GetSpacing() * GetWideScale(), TofuReach(master, bot, TofuIsWide()));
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

// Tofu: one closed ring around the master for every follower, two spacings out (four when wide) however many there are: tanks in front, melee at the sides, ranged and healers behind; while riding, the camera gap straight behind him stays free.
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

        float const gap = TofuRidingShape(master, bot) ? TOFU_CAMERA_GAP : 0.0f;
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
    float GetRange() { return std::min(2.0f * GetSpacing() * GetWideScale(), TofuReach(GetMaster(), bot, TofuIsWide())); }
};

// Tofu: Phalanx (Chris, 2026-12-25): one tight block as close to square as the number of people allows, rows by role from
// the front, with the master in the middle of the first row that has his role and the bots placed around him.
class LineFormation : public MoveAheadFormation
{
public:
    LineFormation(PlayerbotAI* botAI) : MoveAheadFormation(botAI, "line") {}

    WorldLocation GetLocationInternal() override
    {
        Player* master = GetMaster();
        if (!master)
            return Formation::NullLocation;

        std::vector<Player*> const people = GetBlock(master);
        auto const botPlace = std::find(people.begin(), people.end(), bot);
        auto const masterPlace = std::find(people.begin(), people.end(), master);
        if (botPlace == people.end() || masterPlace == people.end())
            return Formation::NullLocation;

        auto const [botSide, botRow] = SlotOf(std::distance(people.begin(), botPlace), people.size());
        auto const [masterSide, masterRow] = SlotOf(std::distance(people.begin(), masterPlace), people.size());
        float const gap = GetGap(people.size());
        return TofuOffsetLocation((botSide - masterSide) * gap, (botRow - masterRow) * gap);
    }

    float GetMaxDistance() override
    {
        Player* master = GetMaster();
        if (!master)
            return GetSlotMaxDistance();

        return TofuGapTolerance(master, bot, GetGap(GetFollowers().size() + 1), GetSpacing());
    }

private:
    // Half as far apart as the other rows.
    static constexpr float TIGHTNESS = 0.5f;

    // A raid of 40 stands seven wide and six deep.
    static size_t GetColumns(size_t people)
    {
        return std::max<size_t>(1, static_cast<size_t>(std::ceil(std::sqrt(static_cast<float>(people)))));
    }

    // Everyone in the block, row after row.
    std::vector<Player*> GetBlock(Player* master)
    {
        std::vector<Player*> people = GetFollowersByRole();
        uint32 const masterPlace = TofuRoleOrder(master);
        size_t const ahead = std::count_if(people.begin(), people.end(), [masterPlace](Player* member)
                                           { return TofuRoleOrder(member) < masterPlace; });
        size_t const total = people.size() + 1;
        size_t const columns = GetColumns(total);
        size_t const rowStart = ahead / columns * columns;
        size_t const middle = rowStart + std::min(columns, total - rowStart) / 2;
        people.insert(people.begin() + std::max(ahead, middle), master);
        return people;
    }

    // Side and row of a place, in gaps; a short last row is centred.
    static std::pair<float, float> SlotOf(size_t index, size_t people)
    {
        size_t const columns = GetColumns(people);
        size_t const row = index / columns;
        size_t const inRow = std::min(columns, people - row * columns);
        return {static_cast<float>(index % columns) - (static_cast<float>(inRow) - 1.0f) / 2.0f,
                static_cast<float>(row)};
    }

    float GetGap(size_t people)
    {
        float const columns = static_cast<float>(GetColumns(people));
        float const rows = std::ceil(static_cast<float>(people) / columns);
        float const farthest = std::max(1.0f, std::hypot(columns - 1.0f, rows - 1.0f));
        return std::min(GetSpacing() * TIGHTNESS * GetWideScale(), TofuReach(GetMaster(), bot, TofuIsWide()) / farthest);
    }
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
        GetGroups(front, back);

        bool const isBack = IsBack(bot);
        float const spacing = GetGap(front.size(), back.size());
        float const depth = isBack ? BackDepth(front.size(), spacing) : 0.0f;
        return TofuRowLocation(isBack ? back : front, !isBack, PER_ROW, master->GetPositionX(), master->GetPositionY(),
                               master->GetPositionZ(), master->GetOrientation(), spacing, depth, 1.0f);
    }

    float GetMaxDistance() override
    {
        std::vector<Player*> front;
        std::vector<Player*> back;
        GetGroups(front, back);
        return TofuGapTolerance(GetMaster(), bot, GetGap(front.size(), back.size()), GetSpacing());
    }

private:
    static constexpr uint32 PER_ROW = 5;
    static constexpr float BACK_DISTANCE = 20.0f;

    void GetGroups(std::vector<Player*>& front, std::vector<Player*>& back)
    {
        for (Player* member : GetFollowersByRole())
            (IsBack(member) ? back : front).push_back(member);
    }

    // The back group's first row, in row spacings behind the master: the front group's rows, his place included, never reach it.
    static float BackDepth(size_t front, float spacing)
    {
        return std::max(BACK_DISTANCE / spacing, static_cast<float>((front + PER_ROW) / PER_ROW));
    }

    // The back group's distance is fixed, so the wide reach holds at both distances and the rows close up until the last one is inside it.
    float GetGap(size_t front, size_t back)
    {
        float constexpr MIN_GAP = 0.5f;
        float const reach = TofuReach(GetMaster(), bot, true);
        float const frontDepth = static_cast<float>(front / PER_ROW);
        float const backRows = back ? static_cast<float>((back - 1) / PER_ROW) : 0.0f;
        float gap = GetRowSpacing();
        while (gap > MIN_GAP && gap * std::hypot(2.0f, back ? BackDepth(front, gap) + backRows : frontDepth) > reach)
            gap *= 0.95f;

        return gap;
    }

    static bool IsBack(Player* player) { return TofuRoleOrder(player) >= TOFU_PLACE_RANGED; }
};

// Tofu: single at the wide distance: every bot hangs far back: it stands still until the master is more than 25 yards away, then closes up to 20 yards on its own side of him, so he can look around, turn, and walk back toward it without moving it. In the air and in vehicles, which move with the core follow, its place is straight behind him.
class HangBackFormation : public MoveAheadFormation
{
public:
    HangBackFormation(PlayerbotAI* botAI) : MoveAheadFormation(botAI, "single") {}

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

// Tofu: every bot in one row through the master across his facing, alternating left and right outward from him, with no second row however many bots there are; the gap between bots shrinks as the row grows so it stays as wide as a four-bot row (two spacings each side), down to 0.4 x spacing, after which the row grows again up to the reach.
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

    // Tofu: half a gap of tolerance (half the spacing when the gap is wider), and none while the bot is within half a gap of the master, so the close neighbours of a squeezed row hold still instead of tripping the 0.75 x spacing guard of GetSlotMaxDistance.
    float GetMaxDistance() override
    {
        float const gap = GetGap(GetFollowers().size());
        Player* master = GetMaster();
        if (ValidateTargetContext(master, bot) && bot->GetExactDist2d(master) < 0.5f * gap)
            return 0.0f;

        return 0.5f * std::min(gap, GetSpacing());
    }

private:
    float GetGap(size_t count)
    {
        float const spacing = GetRowSpacing();
        uint32 const perSide = static_cast<uint32>((count + 1) / 2);
        if (perSide <= 2)
            return spacing;

        float const gap = std::max(0.4f * spacing, spacing * 2.0f / static_cast<float>(perSide));
        return std::min(gap, TofuReach(GetMaster(), bot, TofuIsWide()) / static_cast<float>(perSide));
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

// Tofu: a new formation of that name at that distance, null for an unknown name.
static Formation* TofuCreateFormation(PlayerbotAI* botAI, std::string const& name, bool wide)
{
    Formation* formation = nullptr;
    if (name == "single" || name == "default")
    {
        if (wide)
            formation = new HangBackFormation(botAI);
        else
            formation = new SingleFollowFormation(botAI);
    }
    else if (name == "line")
        formation = new LineFormation(botAI);
    else if (name == "row")
        formation = new HorizontalLineFormation(botAI);
    else if (name == "near")
        formation = new NearFormation(botAI);
    else if (name == "circle")
        formation = new CircleFormation(botAI);
    else if (name == "queue")
        formation = new QueueFormation(botAI);
    else if (name == "arrow")
        formation = new ArrowFormation(botAI);
    else if (name == "ranks")
        formation = new RanksFormation(botAI);
    else if (name == "split")
        formation = new SplitFormation(botAI);
    else if (name == "melee")
        formation = new MeleeFormation(botAI);

    if (formation)
        formation->TofuSetWide(wide);

    return formation;
}

// Tofu: "<name>", "<name> close", "<name> wide", "close", or "wide"; what is not named stays as it is.
bool FormationValue::Load(std::string const formation)
{
    std::string name = value ? value->getName() : "single";
    bool wide = value && value->TofuIsWide();
    bool named = false;
    bool distanced = false;

    std::istringstream words(formation);
    std::string word;
    while (words >> word)
    {
        if (!distanced && (word == "close" || word == "wide"))
        {
            wide = word == "wide";
            distanced = true;
        }
        else if (!named && !distanced)
        {
            name = word;
            named = true;
        }
        else
            return false;
    }

    if (!named && !distanced)
        return false;

    Formation* created = TofuCreateFormation(botAI, name, wide);
    if (!created)
        return false;

    delete value;
    value = created;
    return true;
}

bool SetFormationAction::Execute(Event event)
{
    std::string const formation = event.getParam();

    FormationValue* value = (FormationValue*)context->GetValue<Formation*>("formation");
    if (formation == "?" || formation.empty())
    {
        std::ostringstream str;
        str << "Formation: |cff00ff00" << value->Get()->getName() << (value->Get()->TofuIsWide() ? ", wide" : ", close");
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
            "Please set to any of:|cffffffff single (default), line, row, near, circle, queue, arrow, ranks, split, melee|r, with close or wide after it");
        return false;
    }

    std::ostringstream str;
    str << "Formation set to: " << value->Get()->getName() << (value->Get()->TofuIsWide() ? ", wide" : ", close");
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
