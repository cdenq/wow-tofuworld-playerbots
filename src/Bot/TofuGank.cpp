/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: gankers for mod-autonomous-altbots: random-bot map gankers and assassins, and autonomous alts with
// the gank role (see TofuAutonomousAlt.h, Gankers).

#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "DBCStores.h"
#include "Group.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "PlayerbotAIConfig.h"
#include "Playerbots.h"
#include "RandomPlayerbotMgr.h"
#include "Timer.h"
#include "TofuAutonomousAlt.h"
#include "TofuElites.h"
#include "TofuTemperament.h"

namespace TofuAutonomousAlt
{
namespace
{
std::shared_mutex g_GankMutex;
GankSettings g_GankSettings;
std::unordered_set<ObjectGuid::LowType> g_Gankers;
std::unordered_set<ObjectGuid::LowType> g_Hunting;
std::unordered_set<ObjectGuid::LowType> g_HardcorePlayers;

std::mutex g_GankKillMutex;
std::unordered_map<ObjectGuid::LowType, uint32> g_GankKilledAt;  // victim -> getMSTime() of the kill

std::mutex g_GankTargetMutex;
std::unordered_map<ObjectGuid::LowType, GankClaim> g_GankClaims;  // map ganker or assassin -> its victim

constexpr uint32 OPEN_WORLD_MAPS[] = {0, 1, 530, 571};  // Eastern Kingdoms, Kalimdor, Outland, Northrend

bool IsOpenWorldMapId(uint32 mapId)
{
    for (uint32 id : OPEN_WORLD_MAPS)
        if (id == mapId)
            return true;
    return false;
}

bool AreaHasFlag(uint32 areaId, uint32 flag)
{
    AreaTableEntry const* area = sAreaTableStore.LookupEntry(areaId);
    return area && (area->flags & flag);
}

// A game client drives the character (a selfbot is a real client with a PlayerbotAI).
bool IsClientPlayer(Player* player) { return IsRealPlayer(player) || IsSelfBot(player); }

bool ClaimsVictims(GankTier tier) { return tier != GankTier::NONE && tier != GankTier::ALT; }

bool IsForbiddenPlace(uint32 zoneId, uint32 areaId)
{
    if (sPlayerbotAIConfig.IsPvpProhibited(zoneId, areaId))
        return true;

    for (uint32 id : {zoneId, areaId})
        if (AreaHasFlag(id, AREA_FLAG_CAPITAL) || AreaHasFlag(id, AREA_FLAG_SANCTUARY))
            return true;
    return false;
}
}  // namespace

void SetGankSettings(GankSettings const& settings)
{
    std::unique_lock lock(g_GankMutex);
    g_GankSettings = settings;
}

GankSettings GetGankSettings()
{
    std::shared_lock lock(g_GankMutex);
    return g_GankSettings;
}

void SetGanker(ObjectGuid::LowType guid, bool ganker)
{
    std::unique_lock lock(g_GankMutex);
    if (ganker)
        g_Gankers.insert(guid);
    else
    {
        g_Gankers.erase(guid);
        g_Hunting.erase(guid);
    }
}

void SetHunting(ObjectGuid::LowType guid, bool hunting)
{
    guid = TofuElites::LeadOf(guid);
    {
        std::unique_lock lock(g_GankMutex);
        if (hunting)
            g_Hunting.insert(guid);
        else
            g_Hunting.erase(guid);
    }

    if (!hunting)
        ReleaseGankTarget(guid);
}

GankTier GetGankTier(Player* bot)
{
    if (!bot)
        return GankTier::NONE;

    uint32 const guildId = bot->GetGuildId();
    bool alt = false;
    GankTier guildTier = GankTier::NONE;
    {
        std::shared_lock lock(g_GankMutex);
        if (!g_GankSettings.enable)
            return GankTier::NONE;

        alt = g_Gankers.contains(bot->GetGUID().GetCounter());
        if (guildId && guildId == g_GankSettings.assassinGuildId)
            guildTier = GankTier::ASSASSIN;
        else if (guildId && guildId == g_GankSettings.mapGankerGuildId)
            guildTier = GankTier::MAP;
    }

    if (alt && IsActive(bot))
        return GankTier::ALT;

    if (guildTier != GankTier::NONE && sRandomPlayerbotMgr.IsRandomBot(bot))
        return guildTier;

    if (TofuElites::Traits traits; TofuElites::GetTraits(bot->GetGUID().GetCounter(), traits) && traits.aggressive)
        return GankTier::ELITE;

    return GankTier::NONE;
}

bool IsGanker(Player* bot) { return GetGankTier(bot) != GankTier::NONE; }

bool IsGankGuild(uint32 guildId)
{
    if (!guildId)
        return false;

    std::shared_lock lock(g_GankMutex);
    return guildId == g_GankSettings.mapGankerGuildId || guildId == g_GankSettings.assassinGuildId;
}

bool IsGankTargetTaken(Player* ganker, Player* victim)
{
    GankTier const tier = GetGankTier(ganker);
    if (!victim || !ClaimsVictims(tier))
        return false;

    uint32 const cap = tier == GankTier::ASSASSIN ? std::max<uint32>(1, GetGankSettings().assassinMaxPerVictim) : 1;
    ObjectGuid::LowType const self = TofuElites::LeadOf(ganker->GetGUID().GetCounter());

    std::lock_guard lock(g_GankTargetMutex);
    uint32 others = 0;
    for (auto const& [guid, claim] : g_GankClaims)
        if (guid != self && claim.tier == tier && claim.victim == victim->GetGUID() && ++others >= cap)
            return true;

    return false;
}

bool ClaimGankTarget(Player* ganker, Player* victim)
{
    GankTier const tier = GetGankTier(ganker);
    if (!victim || !ClaimsVictims(tier))
        return true;

    if (IsGankTargetTaken(ganker, victim))
        return false;

    GankClaim claim;
    claim.victim = victim->GetGUID();
    claim.tier = tier;
    if (tier == GankTier::MAP)
        claim.zoneId = victim->GetZoneId();

    ObjectGuid::LowType const self = TofuElites::LeadOf(ganker->GetGUID().GetCounter());
    std::lock_guard lock(g_GankTargetMutex);
    g_GankClaims[self] = claim;
    return true;
}

void ReleaseGankTarget(ObjectGuid::LowType ganker)
{
    ganker = TofuElites::LeadOf(ganker);
    std::lock_guard lock(g_GankTargetMutex);
    g_GankClaims.erase(ganker);
}

GankClaim GetGankClaim(ObjectGuid::LowType ganker)
{
    ganker = TofuElites::LeadOf(ganker);
    std::lock_guard lock(g_GankTargetMutex);
    auto const itr = g_GankClaims.find(ganker);
    return itr != g_GankClaims.end() ? itr->second : GankClaim();
}

void SetGankRideStuck(ObjectGuid::LowType ganker, bool stuck)
{
    ganker = TofuElites::LeadOf(ganker);
    std::lock_guard lock(g_GankTargetMutex);
    if (auto const itr = g_GankClaims.find(ganker); itr != g_GankClaims.end())
        itr->second.stuck = stuck;
}

bool IsHunting(Player* bot)
{
    if (!IsGanker(bot))
        return false;

    ObjectGuid::LowType const self = TofuElites::LeadOf(bot->GetGUID().GetCounter());
    std::shared_lock lock(g_GankMutex);
    return g_Hunting.contains(self);
}

void ReplaceHardcorePlayers(std::vector<ObjectGuid::LowType> const& guids)
{
    std::unique_lock lock(g_GankMutex);
    g_HardcorePlayers = std::unordered_set<ObjectGuid::LowType>(guids.begin(), guids.end());
}

bool IsHardcorePlayer(ObjectGuid::LowType guid)
{
    std::shared_lock lock(g_GankMutex);
    return g_HardcorePlayers.contains(guid);
}

void RecordGankKill(ObjectGuid::LowType victim)
{
    std::lock_guard lock(g_GankKillMutex);
    g_GankKilledAt[victim] = getMSTime();
}

bool IsOnGankCooldown(ObjectGuid::LowType victim)
{
    uint32 const cooldown = GetGankSettings().victimCooldownMs;

    std::lock_guard lock(g_GankKillMutex);
    auto itr = g_GankKilledAt.find(victim);
    if (itr == g_GankKilledAt.end())
        return false;

    if (getMSTimeDiff(itr->second, getMSTime()) < cooldown)
        return true;

    g_GankKilledAt.erase(itr);
    return false;
}

bool IsGankPrey(Player* ganker, Player* victim)
{
    if (!ganker || !victim || ganker == victim || victim->GetTeamId() == ganker->GetTeamId())
        return false;

    if (ganker->GetGroup() && victim->GetGroup() == ganker->GetGroup())
        return false;

    // Gankers never hunt their own guildmates (the ganker guilds are cross-faction).
    // Map gankers and assassins are in different guilds, so they still hunt each other.
    if (ganker->GetGuildId() && victim->GetGuildId() == ganker->GetGuildId())
        return false;

    GankSettings const settings = GetGankSettings();
    GankTier const tier = GetGankTier(ganker);

    // Hunters of every tier hunt characters a human plays; the two settings can add bots.
    if (!IsClientPlayer(victim))
    {
        // Elites only ever hunt people.
        if (tier == GankTier::ELITE)
            return false;
        bool const randomBot = sRandomPlayerbotMgr.IsRandomBot(victim) || sRandomPlayerbotMgr.IsAddclassBot(victim);
        if (randomBot ? !settings.assassinTargetRandomBots : !settings.assassinTargetAltbots)
            return false;
    }

    // An assassin has to belong in the zone its victim is in: a level 40 one never comes to Northrend.
    if (tier == GankTier::ASSASSIN && ganker->GetLevel() < TofuTemperament::ZoneLowestLevel(victim->GetZoneId()))
        return false;

    // The level cap, and for a random bot its disposition, the Hardcore rule, and its appetite.
    if (!TofuTemperament::IsPrey(ganker, victim))
        return false;
    if (TofuTemperament::Applies(ganker))
        return true;

    int32 const levelDiff = int32(ganker->GetLevel()) - int32(victim->GetLevel());  // above 0: the ganker is higher

    bool const hardcore = IsHardcorePlayer(victim->GetGUID().GetCounter()) || IsHardcore(victim);
    if (hardcore)
    {
        if (!IsClientPlayer(victim))
            return false;

        if (tier == GankTier::ASSASSIN)
            return std::abs(levelDiff) <= int32(settings.assassinHardcoreWindow);

        return levelDiff <= int32(settings.hardcoreMaxLevelsAbove) &&
               levelDiff >= -int32(settings.hardcoreMaxLevelsBelow);
    }

    return levelDiff >= 0 && levelDiff <= int32(settings.maxLevelsBelow);
}

bool CanReachGankVictim(Player* victim)
{
    return victim && victim->IsInWorld() && !victim->IsInFlight() && !victim->InBattleground() &&
           !victim->InArena() && IsOpenWorldMapId(victim->GetMapId()) &&
           !IsForbiddenPlace(victim->GetZoneId(), victim->GetAreaId());
}

bool IsGankVictim(Player* ganker, Player* victim, bool sameMapOnly)
{
    if (!ganker || !CanReachGankVictim(victim) || !victim->IsAlive() || !victim->IsPvP() || victim->IsGameMaster())
        return false;

    if (sameMapOnly)
    {
        if (victim->GetMapId() != ganker->GetMapId())
            return false;

        GankClaim const claim = GetGankClaim(ganker->GetGUID().GetCounter());
        if (claim.victim == victim->GetGUID())
        {
            if (claim.zoneId && victim->GetZoneId() != claim.zoneId)
                return false;
        }
        else if (!ganker->IsWithinDist(victim, GetGankSettings().huntRange))
            return false;

        if (!ganker->IsValidAttackTarget(victim))
            return false;
    }

    return !IsOnGankCooldown(victim->GetGUID().GetCounter()) && IsGankPrey(ganker, victim) &&
           TofuTemperament::MayStartFight(ganker, victim);
}

bool IsInGankZone(Player* ganker, Player* victim)
{
    return victim->GetMapId() == ganker->GetMapId() && victim->GetZoneId() == ganker->GetZoneId();
}

bool HasGankVictim(Player* ganker)
{
    GankTier const tier = GetGankTier(ganker);
    if (tier == GankTier::NONE || !ganker->IsInWorld())
        return false;

    // Copied, so that nothing called below takes the registry lock a second time.
    std::vector<Player*> world;
    {
        std::shared_lock lock(*HashMapHolder<Player>::GetLock());
        for (auto const& [guid, player] : ObjectAccessor::GetPlayers())
            if (player && player->IsInWorld())
                world.push_back(player);
    }

    for (Player* victim : world)
    {
        if (tier == GankTier::MAP && !IsInGankZone(ganker, victim))
            continue;
        if (IsGankVictim(ganker, victim, false) && !IsGankTargetTaken(ganker, victim))
            return true;
    }
    return false;
}

Player* FindGankVictim(Player* ganker)
{
    if (!ganker || !ganker->IsInWorld())
        return nullptr;

    Map* map = ganker->GetMap();
    if (!map)
        return nullptr;

    Player* best = nullptr;
    bool bestIsClient = false;
    float bestDistance = 0.0f;

    for (auto const& ref : map->GetPlayers())
    {
        Player* candidate = ref.GetSource();
        if (!IsGankVictim(ganker, candidate, true))
            continue;

        bool const isClient = IsClientPlayer(candidate);
        float const distance = ganker->GetDistance(candidate);
        if (!best || (isClient && !bestIsClient) || (isClient == bestIsClient && distance < bestDistance))
        {
            best = candidate;
            bestIsClient = isClient;
            bestDistance = distance;
        }
    }

    return best;
}
}  // namespace TofuAutonomousAlt
