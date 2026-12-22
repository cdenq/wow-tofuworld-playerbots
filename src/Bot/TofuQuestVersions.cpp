/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: listed class and faction versions of a quest (see TofuQuestVersions.h).

#include "TofuQuestVersions.h"

#include <algorithm>
#include <limits>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>

#include "Creature.h"
#include "GameObject.h"
#include "Map.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QuestDef.h"

namespace TofuQuestVersions
{
namespace
{
// 32
constexpr uint32 CLASSMASK_DEATH_KNIGHT = 1 << (CLASS_DEATH_KNIGHT - 1);
// Human, Dwarf, Night Elf, Gnome, Draenei
constexpr uint32 RACEMASK_ALLIANCE_ONLY = 1101;
// Orc, Undead, Tauren, Troll, Blood Elf
constexpr uint32 RACEMASK_HORDE_ONLY = 690;

struct Spawn
{
    uint32 mapId = 0;
    ObjectGuid::LowType spawnId = 0;
    bool object = false;
};

struct State
{
    std::unordered_map<uint32, std::vector<uint32>> setOf;  // quest -> every quest of its set (itself included)
    uint32 setCount = 0;
    // Quest givers of the listed quests, filled when the sets are set (or on first use when the world data was not
    // loaded yet): quest -> spawns that start it, and that end it.
    std::unordered_map<uint32, std::vector<Spawn>> starters;
    std::unordered_map<uint32, std::vector<Spawn>> enders;
    bool giversBuilt = false;
};

std::shared_mutex g_Lock;
State g_State;

// Builds the spawn lists of every listed quest's starters and enders. Caller holds the write lock.
void BuildGivers(State& state)
{
    state.starters.clear();
    state.enders.clear();
    state.giversBuilt = true;
    if (state.setOf.empty())
        return;

    // creature or object entry -> listed quests it starts or ends
    std::unordered_map<uint32, std::vector<uint32>> creatureStarts, creatureEnds, objectStarts, objectEnds;
    auto collect = [&state](QuestRelations const* relations, std::unordered_map<uint32, std::vector<uint32>>& out)
    {
        if (!relations)
            return;
        for (auto const& [entry, questId] : *relations)
            if (state.setOf.count(questId))
                out[entry].push_back(questId);
    };
    collect(sObjectMgr->GetCreatureQuestRelationMap(), creatureStarts);
    collect(sObjectMgr->GetCreatureQuestInvolvedRelationMap(), creatureEnds);
    collect(sObjectMgr->GetGOQuestRelationMap(), objectStarts);
    collect(sObjectMgr->GetGOQuestInvolvedRelationMap(), objectEnds);

    for (auto const& [spawnId, data] : sObjectMgr->GetAllCreatureData())
    {
        Spawn const spawn{data.mapid, spawnId, false};
        if (auto it = creatureStarts.find(data.id); it != creatureStarts.end())
            for (uint32 questId : it->second)
                state.starters[questId].push_back(spawn);
        if (auto it = creatureEnds.find(data.id); it != creatureEnds.end())
            for (uint32 questId : it->second)
                state.enders[questId].push_back(spawn);
    }
    for (auto const& [spawnId, data] : sObjectMgr->GetAllGOData())
    {
        Spawn const spawn{data.mapid, spawnId, true};
        if (auto it = objectStarts.find(data.id); it != objectStarts.end())
            for (uint32 questId : it->second)
                state.starters[questId].push_back(spawn);
        if (auto it = objectEnds.find(data.id); it != objectEnds.end())
            for (uint32 questId : it->second)
                state.enders[questId].push_back(spawn);
    }
}

// The set's other quests whose class and race the bot meets.
std::vector<Quest const*> Fitting(Player* bot, Quest const* quest)
{
    std::vector<Quest const*> fitting;
    for (uint32 otherId : Others(quest->GetQuestId()))
    {
        Quest const* other = sObjectMgr->GetQuestTemplate(otherId);
        if (other && !ClassOrRaceBlocks(bot, other))
            fitting.push_back(other);
    }
    return fitting;
}

bool InLog(Player* player, uint32 questId) { return player->FindQuestSlot(questId) < MAX_QUEST_LOG_SIZE; }

// In the log or on the quest shelf (mod-tofu-quest-shelf): a shelved quest keeps its status and has no log slot.
bool Holds(Player* player, uint32 questId)
{
    QuestStatus const status = player->GetQuestStatus(questId);
    return status == QUEST_STATUS_INCOMPLETE || status == QUEST_STATUS_COMPLETE || status == QUEST_STATUS_FAILED;
}
}  // namespace

void SetSets(std::vector<std::vector<uint32>> const& sets)
{
    State state;
    for (std::vector<uint32> const& set : sets)
    {
        std::vector<uint32> valid;
        for (uint32 questId : set)
            if (sObjectMgr->GetQuestTemplate(questId) && !state.setOf.count(questId) &&
                std::find(valid.begin(), valid.end(), questId) == valid.end())
                valid.push_back(questId);
        if (valid.size() < 2)
            continue;
        for (uint32 questId : valid)
            state.setOf[questId] = valid;
        ++state.setCount;
    }

    std::unique_lock<std::shared_mutex> guard(g_Lock);
    g_State = std::move(state);
    // The spawn data is loaded before the first config load that has quest templates; build now when it is there.
    if (!sObjectMgr->GetAllCreatureData().empty())
        BuildGivers(g_State);
}

uint32 SetCount()
{
    std::shared_lock<std::shared_mutex> guard(g_Lock);
    return g_State.setCount;
}

std::vector<uint32> AllListed()
{
    std::shared_lock<std::shared_mutex> guard(g_Lock);
    std::vector<uint32> ids;
    ids.reserve(g_State.setOf.size());
    for (auto const& entry : g_State.setOf)
        ids.push_back(entry.first);
    std::sort(ids.begin(), ids.end());
    return ids;
}

std::vector<uint32> Others(uint32 questId)
{
    std::shared_lock<std::shared_mutex> guard(g_Lock);
    std::vector<uint32> others;
    auto it = g_State.setOf.find(questId);
    if (it == g_State.setOf.end())
        return others;
    for (uint32 id : it->second)
        if (id != questId)
            others.push_back(id);
    return others;
}

bool ClassOrRaceBlocks(Player* bot, Quest const* quest)
{
    return !bot->SatisfyQuestClass(quest, false) || !bot->SatisfyQuestRace(quest, false);
}

Quest const* Mine(Player* bot, Quest const* quest)
{
    if (!bot || !quest || !ClassOrRaceBlocks(bot, quest))
        return nullptr;
    std::vector<Quest const*> const fitting = Fitting(bot, quest);
    if (fitting.empty())
        return nullptr;
    for (Quest const* other : fitting)
        if (Holds(bot, other->GetQuestId()))
            return other;
    for (Quest const* other : fitting)
        if (bot->GetQuestRewardStatus(other->GetQuestId()))
            return other;
    for (Quest const* other : fitting)
        if (bot->CanTakeQuest(other, false))
            return other;
    return fitting.front();
}

Quest const* Held(Player* bot, Quest const* quest)
{
    if (!bot || !quest || !ClassOrRaceBlocks(bot, quest))
        return nullptr;
    for (Quest const* other : Fitting(bot, quest))
        if (Holds(bot, other->GetQuestId()))
            return other;
    return nullptr;
}

Quest const* ForTake(Player* bot, Quest const* quest)
{
    if (!bot || !quest || !ClassOrRaceBlocks(bot, quest))
        return nullptr;
    for (Quest const* other : Fitting(bot, quest))
        if (bot->GetQuestStatus(other->GetQuestId()) == QUEST_STATUS_NONE && bot->CanTakeQuest(other, false) &&
            bot->CanAddQuest(other, false))
            return other;
    return nullptr;
}

bool MasterHasAny(Player* master, uint32 questId)
{
    if (!master)
        return false;
    if (InLog(master, questId) || master->GetQuestRewardStatus(questId))
        return true;
    for (uint32 otherId : Others(questId))
        if (InLog(master, otherId) || master->GetQuestRewardStatus(otherId))
            return true;
    return false;
}

Object* FindGiver(Player* bot, Quest const* quest, bool forReward)
{
    if (!bot || !quest || !bot->IsInWorld())
        return nullptr;
    Map* map = bot->GetMap();
    if (!map)
        return nullptr;

    std::vector<Spawn> spawns;
    {
        std::shared_lock<std::shared_mutex> guard(g_Lock);
        if (g_State.giversBuilt)
        {
            auto const& index = forReward ? g_State.enders : g_State.starters;
            if (auto it = index.find(quest->GetQuestId()); it != index.end())
                spawns = it->second;
        }
    }
    if (spawns.empty())
    {
        bool build = false;
        {
            std::shared_lock<std::shared_mutex> guard(g_Lock);
            build = !g_State.giversBuilt && !g_State.setOf.empty();
        }
        if (build)
        {
            std::unique_lock<std::shared_mutex> guard(g_Lock);
            if (!g_State.giversBuilt)
                BuildGivers(g_State);
            auto const& index = forReward ? g_State.enders : g_State.starters;
            if (auto it = index.find(quest->GetQuestId()); it != index.end())
                spawns = it->second;
        }
    }

    uint32 const questId = quest->GetQuestId();
    Object* best = nullptr;
    float bestDist = std::numeric_limits<float>::max();
    for (Spawn const& spawn : spawns)
    {
        if (spawn.mapId != bot->GetMapId())
            continue;
        WorldObject* found = nullptr;
        if (spawn.object)
        {
            auto bounds = map->GetGameObjectBySpawnIdStore().equal_range(spawn.spawnId);
            for (auto it = bounds.first; it != bounds.second && !found; ++it)
                if (it->second && it->second->IsInWorld() && it->second->isSpawned())
                    found = it->second;
        }
        else
        {
            auto bounds = map->GetCreatureBySpawnIdStore().equal_range(spawn.spawnId);
            for (auto it = bounds.first; it != bounds.second && !found; ++it)
                if (it->second && it->second->IsInWorld() && it->second->IsAlive())
                    found = it->second;
        }
        if (!found || !(forReward ? found->hasInvolvedQuest(questId) : found->hasQuest(questId)))
            continue;
        float const dist = bot->GetExactDist(found);
        if (dist < bestDist)
        {
            bestDist = dist;
            best = found;
        }
    }
    return best;
}

std::string Label(Quest const* masterQuest, Quest const* mine)
{
    if (!masterQuest || !mine)
        return "version";
    std::string faction;
    uint32 const mineRaces = mine->GetAllowableRaces();
    if (mineRaces != masterQuest->GetAllowableRaces())
    {
        if (mineRaces && !(mineRaces & ~RACEMASK_ALLIANCE_ONLY))
            faction = "Alliance";
        else if (mineRaces && !(mineRaces & ~RACEMASK_HORDE_ONLY))
            faction = "Horde";
        else
            faction = "race";
    }
    std::string role;
    uint32 const mineClasses = mine->GetRequiredClasses();
    if (mineClasses != masterQuest->GetRequiredClasses())
    {
        if (mineClasses == CLASSMASK_DEATH_KNIGHT)
            role = "death knight";
        else if (masterQuest->GetRequiredClasses() == CLASSMASK_DEATH_KNIGHT)
            role = "non-death knight";
        else
            role = "class";
    }
    std::string label = faction;
    if (!role.empty())
        label += (label.empty() ? "" : " ") + role;
    return label.empty() ? "version" : label + " version";
}

std::string GiverName(Object const* giver)
{
    if (!giver)
        return "";
    if (Creature const* creature = giver->ToCreature())
        return creature->GetName();
    if (GameObject const* object = giver->ToGameObject())
        return object->GetName();
    return "";
}
}  // namespace TofuQuestVersions
