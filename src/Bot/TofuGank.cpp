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
std::unordered_map<ObjectGuid::LowType, ObjectGuid::LowType> g_AssassinTargets;  // assassin -> its victim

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

// The victim the assassin has claimed, or 0.
ObjectGuid::LowType ClaimedTarget(ObjectGuid::LowType assassin)
{
    std::lock_guard lock(g_GankTargetMutex);
    auto const itr = g_AssassinTargets.find(assassin);
    return itr != g_AssassinTargets.end() ? itr->second : 0;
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
    if (!ganker || !victim || GetGankTier(ganker) != GankTier::ASSASSIN)
        return false;

    uint32 const cap = std::max<uint32>(1, GetGankSettings().assassinMaxPerVictim);
    ObjectGuid::LowType const self = ganker->GetGUID().GetCounter();
    ObjectGuid::LowType const target = victim->GetGUID().GetCounter();

    std::lock_guard lock(g_GankTargetMutex);
    uint32 others = 0;
    for (auto const& [assassin, victimGuid] : g_AssassinTargets)
        if (assassin != self && victimGuid == target && ++others >= cap)
            return true;

    return false;
}

bool ClaimGankTarget(Player* ganker, Player* victim)
{
    if (!ganker || !victim || GetGankTier(ganker) != GankTier::ASSASSIN)
        return true;

    if (IsGankTargetTaken(ganker, victim))
        return false;

    std::lock_guard lock(g_GankTargetMutex);
    g_AssassinTargets[ganker->GetGUID().GetCounter()] = victim->GetGUID().GetCounter();
    return true;
}

void ReleaseGankTarget(ObjectGuid::LowType ganker)
{
    std::lock_guard lock(g_GankTargetMutex);
    g_AssassinTargets.erase(ganker);
}

void ReleaseGankTarget(ObjectGuid::LowType ganker, ObjectGuid::LowType victim)
{
    std::lock_guard lock(g_GankTargetMutex);
    auto const itr = g_AssassinTargets.find(ganker);
    if (itr != g_AssassinTargets.end() && itr->second == victim)
        g_AssassinTargets.erase(itr);
}

bool IsHunting(Player* bot)
{
    if (!IsGanker(bot))
        return false;

    std::shared_lock lock(g_GankMutex);
    return g_Hunting.contains(bot->GetGUID().GetCounter());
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

bool IsGankVictim(Player* ganker, Player* victim, bool sameMapOnly)
{
    if (!ganker || !victim || ganker == victim || !victim->IsInWorld() || !victim->IsAlive())
        return false;

    if (victim->GetTeamId() == ganker->GetTeamId() || !victim->IsPvP() || victim->IsGameMaster())
        return false;

    if (victim->IsInFlight() || victim->InBattleground() || victim->InArena() || !IsOpenWorldMapId(victim->GetMapId()))
        return false;

    if (ganker->GetGroup() && victim->GetGroup() == ganker->GetGroup())
        return false;

    // Gankers never hunt their own guildmates (the ganker guilds are cross-faction).
    // Map gankers and assassins are in different guilds, so they still hunt each other.
    if (ganker->GetGuildId() && victim->GetGuildId() == ganker->GetGuildId())
        return false;

    uint32 const zoneId = victim->GetZoneId();
    uint32 const areaId = victim->GetAreaId();
    if (sPlayerbotAIConfig.IsPvpProhibited(zoneId, areaId))
        return false;

    for (uint32 id : {zoneId, areaId})
        if (AreaHasFlag(id, AREA_FLAG_CAPITAL) || AreaHasFlag(id, AREA_FLAG_SANCTUARY))
            return false;

    GankSettings const settings = GetGankSettings();
    GankTier const tier = GetGankTier(ganker);

    if (tier == GankTier::ASSASSIN && !IsClientPlayer(victim))
    {
        bool const randomBot = sRandomPlayerbotMgr.IsRandomBot(victim) || sRandomPlayerbotMgr.IsAddclassBot(victim);
        if (randomBot ? !settings.assassinTargetRandomBots : !settings.assassinTargetAltbots)
            return false;
    }

    if (sameMapOnly)
    {
        bool const farRange = tier == GankTier::MAP ||
                              (tier == GankTier::ASSASSIN &&
                               ClaimedTarget(ganker->GetGUID().GetCounter()) == victim->GetGUID().GetCounter());
        float const range = farRange ? settings.mapHuntRange : settings.huntRange;
        if (victim->GetMapId() != ganker->GetMapId() || !ganker->IsWithinDist(victim, range))
            return false;

        if (!ganker->IsValidAttackTarget(victim))
            return false;
    }

    if (IsOnGankCooldown(victim->GetGUID().GetCounter()))
        return false;

    // The guild, the level cap, and for a random bot its disposition, the Hardcore rule, and its appetite.
    if (!TofuTemperament::MayStartFight(ganker, victim))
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
        if ((tier == GankTier::MAP && victim->GetMapId() != ganker->GetMapId()))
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

    // An assassin first looks for the victim it came for.
    if (ObjectGuid::LowType const claimed = ClaimedTarget(ganker->GetGUID().GetCounter()))
    {
        Player* victim = ObjectAccessor::GetPlayer(*ganker, ObjectGuid::Create<HighGuid::Player>(claimed));
        if (victim && IsGankVictim(ganker, victim, true))
            return victim;
    }

    Map* map = ganker->GetMap();
    if (!map)
        return nullptr;

    Player* best = nullptr;
    bool bestIsClient = false;
    float bestDistance = 0.0f;

    for (auto const& ref : map->GetPlayers())
    {
        Player* candidate = ref.GetSource();
        if (!IsGankVictim(ganker, candidate, true) || IsGankTargetTaken(ganker, candidate))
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
