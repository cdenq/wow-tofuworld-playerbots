/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuElites.h"

#include "CharacterCache.h"
#include "Config.h"
#include "Group.h"
#include "GroupMgr.h"
#include "Log.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "PlayerbotsDatabase.h"
#include "Random.h"
#include "StringFormat.h"
#include "TofuAutonomousAlt.h"
#include "TofuPopulation.h"

#include <algorithm>
#include <array>
#include <map>
#include <shared_mutex>
#include <unordered_map>

namespace TofuElites
{
namespace
{
constexpr float REGROUP_DISTANCE = 150.0f;  // farther behind, a member is teleported to its leader
constexpr char const* JOB_NAMES[] = {"free spec", "healer", "melee", "ranged"};
constexpr char const* SIZE_NAMES[] = {"none", "solo", "duo", "trio"};

struct Settings
{
    uint32 aggressivePct = 25;
    UnitShares shares;
    uint32 appetiteMin = 1;
    uint32 appetiteMax = 3;
};

struct Elite
{
    uint32 unit = 0;
    Job job = Job::ANY;
    bool specDone = true;
    uint32 lead = 0;  // the first member of its unit
    uint32 gearTier = 0;
    bool gearDone = false;
    Traits traits;
};

Settings g_Settings;  // written once, before any bot exists

// The world thread writes under the lock and reads without it; map threads read under it.
std::shared_mutex g_Mutex;
std::unordered_map<uint32, Elite> g_Elites;
std::map<uint32, std::vector<uint32>> g_Units;  // unit -> members, the leader first; world thread only

ObjectGuid PlayerGuid(uint32 guid) { return ObjectGuid::Create<HighGuid::Player>(guid); }

std::mt19937& Rng()
{
    static std::mt19937 rng(std::random_device{}());
    return rng;
}

std::string RowSql(uint32 guid, Elite const& elite)
{
    return Acore::StringFormat(
        "REPLACE INTO playerbots_tofu_elites (guid, unit, job, spec_done, aggressive, tenacity, appetite, gear_tier, "
        "gear_done) VALUES ({}, {}, {}, {}, {}, {}, {}, {}, {})",
        guid, elite.unit, uint32(elite.job), uint32(elite.specDone), uint32(elite.traits.aggressive),
        uint32(elite.traits.tenacity), elite.traits.appetite, elite.gearTier, uint32(elite.gearDone));
}

// The healer never leads; the others by guid, so the leader stays the same.
void SortMembers(std::vector<uint32>& members)
{
    std::sort(members.begin(), members.end(),
              [](uint32 a, uint32 b)
              {
                  bool const healerA = g_Elites[a].job == Job::HEALER;
                  bool const healerB = g_Elites[b].job == Job::HEALER;
                  return healerA != healerB ? healerB : a < b;
              });
}

// A member that can be grouped now. One that still has to start over is left alone: that needs a bot without a group.
bool IsReady(Player* bot)
{
    return bot && bot->IsInWorld() && !bot->IsBeingTeleported() && !bot->IsDuringRemoveFromWorld() &&
           !bot->InBattleground() && !bot->InArena() && !bot->InBattlegroundQueue() && !bot->InBattlefield() &&
           !bot->GetMap()->Instanceable() && !bot->IsUsingLfg() && GET_PLAYERBOT_AI(bot) &&
           !GET_PLAYERBOT_AI(bot)->HasGameClientMaster() &&
           !TofuPopulation::ChecksRestart(bot->GetGUID().GetCounter());
}

bool HoldsOnlyUnit(Group* group, std::vector<uint32> const& members)
{
    for (Group::MemberSlot const& slot : group->GetMemberSlots())
        if (std::find(members.begin(), members.end(), slot.guid.GetCounter()) == members.end())
            return false;
    return true;
}

void SetStrategies(PlayerbotAI* botAI, std::initializer_list<char const*> on, std::initializer_list<char const*> off)
{
    for (char const* name : off)
        if (botAI->HasStrategy(name, BOT_STATE_NON_COMBAT))
            botAI->ChangeStrategy(std::string("-") + name, BOT_STATE_NON_COMBAT);
    for (char const* name : on)
        if (!botAI->HasStrategy(name, BOT_STATE_NON_COMBAT))
            botAI->ChangeStrategy(std::string("+") + name, BOT_STATE_NON_COMBAT);
}

// The unit's group with everyone who is ready, or nullptr.
Group* BuildGroup(std::vector<uint32> const& members, std::vector<Player*> const& ready)
{
    Group* group = nullptr;
    for (Player* bot : ready)
    {
        Group* own = bot->GetGroup();
        if (!own)
            continue;
        if (!HoldsOnlyUnit(own, members))
            return nullptr;  // a GM leads it, or the Dungeon Finder put it there
        if (!group)
            group = own;
        else if (own != group)
            bot->RemoveFromGroup();
    }

    if (!group)
    {
        group = new Group();
        if (!group->Create(ready.front()))
        {
            delete group;
            return nullptr;
        }
        sGroupMgr->AddGroup(group);
    }

    for (Player* bot : ready)
        if (!bot->GetGroup() && !group->IsFull())
            group->AddMember(bot);
    return ready.front()->GetGroup();
}

void UpdateUnit(std::vector<uint32> const& members)
{
    std::vector<Player*> ready;
    std::vector<uint32> gone;
    for (uint32 guid : members)
    {
        Player* bot = ObjectAccessor::FindConnectedPlayer(PlayerGuid(guid));
        if (!bot)
            gone.push_back(guid);
        else if (IsReady(bot))
            ready.push_back(bot);
    }

    // Who logged out leaves the party. The group may be gone after a removal, so it is looked up again each time.
    for (uint32 guid : gone)
        for (Player* bot : ready)
            if (Group* group = bot->GetGroup(); group && group->IsMember(PlayerGuid(guid)))
            {
                group->RemoveMember(PlayerGuid(guid));
                break;
            }

    // A bot left over from an earlier session in its own party cannot start over there.
    for (uint32 guid : members)
        if (Player* bot = ObjectAccessor::FindConnectedPlayer(PlayerGuid(guid)))
            if (bot->IsInWorld() && TofuPopulation::ChecksRestart(guid) && bot->GetGroup() &&
                HoldsOnlyUnit(bot->GetGroup(), members))
                bot->RemoveFromGroup();

    if (ready.size() < 2)
        return;

    Group* group = BuildGroup(members, ready);
    if (!group)
        return;

    Player* leader = ready.front();
    if (group->GetLeaderGUID() != leader->GetGUID())
        group->ChangeLeader(leader->GetGUID());
    if (!TofuAutonomousAlt::IsHunting(leader))  // a hunt has its own (TofuEliteFights)
        SetStrategies(GET_PLAYERBOT_AI(leader), {"grind", "new rpg"}, {"follow", "bg", "lfg"});

    for (Player* bot : ready)
    {
        if (bot == leader || bot->GetGroup() != group)
            continue;

        PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot);
        if (botAI->GetMaster() != leader)
            botAI->SetMaster(leader);
        SetStrategies(botAI, {"follow"}, {"grind", "new rpg", "stay", "bg", "lfg"});

        bool const inReach = bot->GetMapId() == leader->GetMapId() && bot->IsWithinDistInMap(leader, REGROUP_DISTANCE);
        if (!inReach && bot->IsAlive() && !bot->IsInCombat() && !bot->IsInFlight() && leader->IsAlive() &&
            !leader->IsInFlight() && !leader->IsInCombat())
            bot->TeleportTo(leader->GetMapId(), leader->GetPositionX(), leader->GetPositionY(), leader->GetPositionZ(),
                            leader->GetOrientation());
    }
}
}  // namespace

void Load()
{
    static bool loaded = false;
    if (loaded)
        return;
    loaded = true;

    auto const number = [](char const* key, uint32 fallback)
    { return sConfigMgr->GetOption<uint32>(std::string("Playerbots.") + key, fallback); };

    g_Settings.aggressivePct = std::min<uint32>(100, number("TofuElites.AggressivePct", 25));
    g_Settings.shares.duoPct = std::min<uint32>(100, number("TofuElites.DuoPct", 25));
    g_Settings.shares.trioPct = std::min<uint32>(100 - g_Settings.shares.duoPct, number("TofuElites.TrioPct", 25));
    g_Settings.appetiteMin = std::max<uint32>(1, number("TofuTemperament.AppetiteMin", 1));
    g_Settings.appetiteMax = std::max(g_Settings.appetiteMin, number("TofuTemperament.AppetiteMax", 3));
}

void Prepare(std::vector<Member> members, bool canLogInTogether)
{
    std::unordered_map<uint32, Elite> stored;
    std::map<uint32, uint32> sizes;
    if (QueryResult result = PlayerbotsDatabase.Query(
            "SELECT guid, unit, job, spec_done, aggressive, tenacity, appetite, gear_tier, gear_done "
            "FROM playerbots_tofu_elites"))
    {
        do
        {
            Field* fields = result->Fetch();
            Elite elite;
            elite.unit = fields[1].Get<uint32>();
            elite.job = static_cast<Job>(std::min<uint8>(fields[2].Get<uint8>(), 3));
            elite.specDone = fields[3].Get<uint8>() != 0;
            elite.traits.aggressive = fields[4].Get<uint8>() != 0;
            elite.traits.tenacity = static_cast<TofuTemperament::Tenacity>(
                std::min<uint32>(fields[5].Get<uint8>(), TofuTemperament::TENACITY_COUNT - 1));
            elite.traits.appetite = std::max<uint32>(1, fields[6].Get<uint8>());
            elite.gearTier = fields[7].Get<uint8>();
            elite.gearDone = fields[8].Get<uint8>() != 0;
            stored[fields[0].Get<uint32>()] = elite;
            ++sizes[elite.unit];
        } while (result->NextRow());
    }

    for (Member& member : members)
        if (auto const it = stored.find(member.guid); it != stored.end())
        {
            member.unit = it->second.unit;
            member.job = it->second.job;
        }

    UnitShares const shares = canLogInTogether ? g_Settings.shares : UnitShares{0, 0};
    if (!canLogInTogether)
        std::erase_if(sizes, [](auto const& entry) { return entry.second > 1; });
    FormUnits(members, {sizes.begin(), sizes.end()}, shares, Rng());

    std::unordered_map<uint32, Elite> elites;
    std::map<uint32, Traits> traits;  // of the new units
    PlayerbotsDatabaseTransaction trans = PlayerbotsDatabase.BeginTransaction();
    for (Member const& member : members)
    {
        Elite elite;
        if (!member.isNew)
        {
            elite = stored[member.guid];
            if (!elite.gearTier)  // stored before elites had gear tiers
            {
                elite.gearTier = RollGearTier(elite.job == Job::ANY, Rng());
                trans->Append(RowSql(member.guid, elite));
            }
        }
        else
        {
            auto [it, inserted] = traits.try_emplace(member.unit);
            if (inserted)
            {
                it->second.aggressive = urand(1, 100) <= g_Settings.aggressivePct;
                it->second.tenacity =
                    static_cast<TofuTemperament::Tenacity>(urand(0, TofuTemperament::TENACITY_COUNT - 1));
                it->second.appetite = urand(g_Settings.appetiteMin, g_Settings.appetiteMax);
            }
            elite.unit = member.unit;
            elite.job = member.job;
            elite.specDone = member.job == Job::ANY;
            elite.traits = it->second;
            elite.gearTier = RollGearTier(member.job == Job::ANY, Rng());
            trans->Append(RowSql(member.guid, elite));
        }
        elites[member.guid] = elite;
        g_Units[elite.unit].push_back(member.guid);
    }
    for (auto const& [guid, elite] : stored)
        if (!elites.contains(guid))
            trans->Append(Acore::StringFormat("DELETE FROM playerbots_tofu_elites WHERE guid = {}", guid));
    PlayerbotsDatabase.CommitTransaction(trans);

    {
        std::unique_lock lock(g_Mutex);
        g_Elites = std::move(elites);
        for (auto& [unit, guids] : g_Units)
        {
            SortMembers(guids);
            for (uint32 guid : guids)
                g_Elites[guid].lead = guids.front();
        }
    }

    std::array<uint32, 4> counts{};
    uint32 aggressive = 0;
    for (auto const& [unit, guids] : g_Units)
    {
        ++counts[std::min<std::size_t>(guids.size(), 3)];
        aggressive += g_Elites[guids.front()].traits.aggressive;
    }
    LOG_INFO("server.loading",
             "TofuElites: {} elites in {} units: {} solo(s), {} duo(s), {} trio(s); {} unit(s) aggressive, {} new.",
             g_Elites.size(), g_Units.size(), counts[1], counts[2], counts[3], aggressive, traits.size());
}

uint32 UnitOf(uint32 guid)
{
    std::shared_lock lock(g_Mutex);
    auto const it = g_Elites.find(guid);
    return it != g_Elites.end() ? it->second.unit : 0;
}

bool IsElite(uint32 guid) { return UnitOf(guid) != 0; }

bool GetTraits(uint32 guid, Traits& out)
{
    std::shared_lock lock(g_Mutex);
    auto const it = g_Elites.find(guid);
    if (it == g_Elites.end())
        return false;
    out = it->second.traits;
    return true;
}

bool InUnitGroup(Player* bot)
{
    Group const* group = bot ? bot->GetGroup() : nullptr;
    if (!group)
        return false;

    std::shared_lock lock(g_Mutex);
    auto const self = g_Elites.find(bot->GetGUID().GetCounter());
    auto const leader = g_Elites.find(group->GetLeaderGUID().GetCounter());
    return self != g_Elites.end() && leader != g_Elites.end() && self->second.unit == leader->second.unit;
}

bool RefusesInvite(Player* bot, Player* inviter)
{
    return bot && inviter && IsElite(bot->GetGUID().GetCounter()) && inviter->GetSession() &&
           inviter->GetSession()->GetSecurity() == SEC_PLAYER;
}

int32 SpecTemplate(Player* bot)
{
    std::shared_lock lock(g_Mutex);
    auto const it = g_Elites.find(bot->GetGUID().GetCounter());
    return it != g_Elites.end() ? SpecFor(bot->getClass(), it->second.job) : -1;
}

bool NeedsNewSpec(uint32 guid)
{
    auto const it = g_Elites.find(guid);
    return it != g_Elites.end() && !it->second.specDone;
}

void GotNewSpec(uint32 guid)
{
    auto const it = g_Elites.find(guid);
    if (it == g_Elites.end() || it->second.specDone)
        return;
    {
        std::unique_lock lock(g_Mutex);
        it->second.specDone = true;
    }
    PlayerbotsDatabase.Execute(RowSql(guid, it->second));
}

uint32 GearTier(uint32 guid)
{
    std::shared_lock lock(g_Mutex);
    auto const it = g_Elites.find(guid);
    return it != g_Elites.end() ? it->second.gearTier : 0;
}

bool NeedsGear(uint32 guid)
{
    auto const it = g_Elites.find(guid);
    return it != g_Elites.end() && !it->second.gearDone;
}

void GotGear(uint32 guid)
{
    auto const it = g_Elites.find(guid);
    if (it == g_Elites.end())
        return;
    {
        std::unique_lock lock(g_Mutex);
        it->second.gearDone = true;
    }
    PlayerbotsDatabase.Execute(RowSql(guid, it->second));
}

uint32 LeadOf(uint32 guid)
{
    std::shared_lock lock(g_Mutex);
    auto const it = g_Elites.find(guid);
    return it != g_Elites.end() && it->second.lead ? it->second.lead : guid;
}

std::map<uint32, std::vector<uint32>> const& Units() { return g_Units; }

Job JobOf(uint32 guid)
{
    auto const it = g_Elites.find(guid);
    return it != g_Elites.end() ? it->second.job : Job::ANY;
}

void Update()
{
    for (auto const& [unit, members] : g_Units)
        if (members.size() > 1)
            UpdateUnit(members);
}

std::string Describe(uint32 guid)
{
    auto const it = g_Elites.find(guid);
    if (it == g_Elites.end())
        return "";

    std::vector<uint32> const& members = g_Units[it->second.unit];
    std::string text = Acore::StringFormat("{}, {}, gear tier {}", SIZE_NAMES[std::min<std::size_t>(members.size(), 3)],
                                           JOB_NAMES[static_cast<std::size_t>(it->second.job)], it->second.gearTier);
    bool first = true;
    for (uint32 other : members)
    {
        std::string name;
        if (other == guid || !sCharacterCache->GetCharacterNameByGuid(PlayerGuid(other), name))
            continue;
        text += (first ? ", with " : " and ") + name;
        first = false;
    }
    return text;
}
}  // namespace TofuElites
