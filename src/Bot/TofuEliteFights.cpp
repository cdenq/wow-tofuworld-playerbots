/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuEliteFights.h"

#include "Corpse.h"
#include "DBCStores.h"
#include "GameTime.h"
#include "Group.h"
#include "Log.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "Random.h"
#include "RandomPlayerbotMgr.h"
#include "TofuAutonomousAlt.h"
#include "TofuElites.h"
#include "TofuModes.h"
#include "TofuPopulation.h"
#include "TofuTemperament.h"
#include "TravelMgr.h"

#include <algorithm>
#include <limits>
#include <map>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>

namespace TofuElites
{
namespace
{
constexpr uint32 TICK_MS = 1000;
constexpr uint32 HUNT_TICK_SECONDS = 10;
constexpr float FIGHT_RANGE = 80.0f;       // enemies farther from a member are not in its fight
constexpr float TOGETHER_RANGE = 60.0f;    // a gathered unit is this close to its first member
constexpr float RALLY_HEALTH = 65.0f;      // bots eat below this
constexpr float RALLY_MANA = 40.0f;
constexpr uint32 RALLY_SECONDS = 240;      // the longest wait for the others
constexpr uint32 FOE_SECONDS = 300;        // it goes back to an enemy this long after the last blow
constexpr uint32 HEALER_SECONDS = 150;     // the longest a dead member waits for its healer
constexpr uint32 REVIVE_SECONDS = 480;     // later the random-bot manager revives it as any other bot
constexpr float GHOST_SPEED = 8.75f;       // yards per second
constexpr uint32 GHOST_SECONDS = 180;      // the longest way back to the body
constexpr float AT_BODY = 30.0f;
constexpr float MAX_RIDE = 3000.0f;        // no victim farther than this from a flight master (as assassins)
constexpr uint32 START_HUNT_SECONDS = 300;  // a unit that is not ready to leave by then gives the hunt up

struct Mate
{
    bool dead = false;
    uint32 diedAt = 0;       // unix time
    uint32 ghostSince = 0;
    uint32 ghostWay = 0;     // seconds
    std::map<uint32, uint32> deathsTo;  // killer -> count this session
};

struct Fight
{
    // Read by map threads.
    ObjectGuid foe;
    bool rallied = true;
    bool healerAlive = false;
    bool lost = false;
    std::unordered_set<uint32> doneWith;  // characters it leaves alone for the session

    // World thread only.
    std::map<uint32, uint32> kills;  // victim -> count this session
    uint32 foeSeen = 0;              // unix time of the last fight with a player
    uint32 rallySince = 0;
    uint32 huntWaitSince = 0;
    bool hunting = false;
    uint32 hunter = 0;  // the leader that carries the hunt's strategies
    bool left = false;  // lost, and already sent to another zone
    std::unordered_set<uint32> unreachable;
};

struct Kill
{
    uint32 killer = 0;
    uint32 killed = 0;
};

// Mates, and what a Fight shows to map threads, are written under the lock; the world thread reads its own writes without.
std::shared_mutex g_Mutex;
std::unordered_map<uint32, Mate> g_Mates;    // elite -> its death
std::unordered_map<uint32, Fight> g_Fights;  // first member of the unit -> fight
std::vector<Kill> g_NewKills;

uint32 Now() { return static_cast<uint32>(GameTime::GetGameTime().count()); }
uint32 Low(Player const* player) { return player->GetGUID().GetCounter(); }
Player* Find(uint32 guid) { return ObjectAccessor::FindConnectedPlayer(ObjectGuid::Create<HighGuid::Player>(guid)); }

bool IsPlayedByHuman(Player* player) { return IsRealPlayer(player) || IsSelfBot(player); }

// In the open world and free to act for its unit.
bool IsOut(Player* bot)
{
    return bot->IsInWorld() && !bot->IsBeingTeleported() && !bot->IsDuringRemoveFromWorld() && !bot->InBattleground() &&
           !bot->InArena() && !bot->InBattlegroundQueue() && !bot->InBattlefield() && !bot->GetMap()->Instanceable() &&
           GET_PLAYERBOT_AI(bot) && !GET_PLAYERBOT_AI(bot)->HasGameClientMaster();
}

bool CanTravel(Player* bot) { return IsOut(bot) && bot->IsAlive() && !bot->IsInCombat() && !bot->IsInFlight(); }

// The character and everyone in its group.
std::vector<uint32> EnemyGroupOf(uint32 guid)
{
    std::vector<uint32> members;
    Player* player = Find(guid);
    if (Group* group = player ? player->GetGroup() : nullptr)
        for (Group::MemberSlot const& slot : group->GetMemberSlots())
            members.push_back(slot.guid.GetCounter());
    if (std::find(members.begin(), members.end(), guid) == members.end())
        members.push_back(guid);
    return members;
}

double DeathToll(std::vector<uint32> const& unit, std::vector<uint32> const& enemies)
{
    std::vector<uint32> counts;
    for (uint32 guid : unit)
    {
        uint32 count = 0;
        if (auto const mate = g_Mates.find(guid); mate != g_Mates.end())
            for (uint32 enemy : enemies)
                if (auto const it = mate->second.deathsTo.find(enemy); it != mate->second.deathsTo.end())
                    count += it->second;
        counts.push_back(count);
    }
    return Toll(counts);
}

double KillToll(Fight const& fight, std::vector<uint32> const& enemies)
{
    std::vector<uint32> counts;
    for (uint32 enemy : enemies)
    {
        auto const it = fight.kills.find(enemy);
        counts.push_back(it != fight.kills.end() ? it->second : 0);
    }
    return Toll(counts);
}

// The kills since the last tick: tenacity and appetite.
void CountKills()
{
    std::vector<Kill> kills;
    {
        std::unique_lock lock(g_Mutex);
        kills.swap(g_NewKills);
    }

    for (Kill const& kill : kills)
    {
        Traits traits;
        if (GetTraits(kill.killed, traits))
        {
            uint32 const lead = LeadOf(kill.killed);
            std::vector<uint32> const enemies = EnemyGroupOf(kill.killer);
            std::unique_lock lock(g_Mutex);
            ++g_Mates[kill.killed].deathsTo[kill.killer];
            auto const unit = Units().find(UnitOf(kill.killed));
            if (unit != Units().end() && DeathToll(unit->second, enemies) >= TenacityLimit(uint32(traits.tenacity)))
            {
                Fight& fight = g_Fights[lead];
                fight.lost = true;
                fight.doneWith.insert(enemies.begin(), enemies.end());
            }
        }
        if (GetTraits(kill.killer, traits))
        {
            std::vector<uint32> const enemies = EnemyGroupOf(kill.killed);
            std::unique_lock lock(g_Mutex);
            Fight& fight = g_Fights[LeadOf(kill.killer)];
            ++fight.kills[kill.killed];
            if (KillToll(fight, enemies) >= traits.appetite)
                fight.doneWith.insert(enemies.begin(), enemies.end());
        }
    }
}

// Players the bot fights now.
void AddEnemies(Player* bot, std::vector<Player*>& enemies)
{
    for (auto const& [guid, ref] : bot->GetCombatManager().GetPvPCombatRefs())
    {
        Unit* other = ref->GetOther(bot);
        Player* enemy = other ? other->GetCharmerOrOwnerPlayerOrPlayerItself() : nullptr;
        if (enemy && enemy != bot && enemy->IsInWorld() && enemy->IsAlive() && bot->IsWithinDistInMap(enemy, FIGHT_RANGE))
            enemies.push_back(enemy);
    }
}

// The way of a dead member back to its body, where it revives when the core's delay is over, at half health as every
// player. Nobody alive sees a ghost, so it does not walk: it arrives when it would have.
void BringGhostToBody(Player* bot, Mate& mate, uint32 now)
{
    if (!bot->HasPlayerFlag(PLAYER_FLAGS_GHOST) || !bot->HasCorpse())
        return;
    WorldLocation const body = bot->GetCorpseLocation();
    if (body.GetMapId() == bot->GetMapId() && bot->GetExactDist(&body) <= AT_BODY)
    {
        if (!bot->HasCorpseReclaimDelay())
        {
            bot->ResurrectPlayer(0.5f);
            bot->SpawnCorpseBones();
        }
        return;
    }

    if (!mate.ghostSince)
    {
        mate.ghostSince = now;
        mate.ghostWay = body.GetMapId() == bot->GetMapId()
                            ? std::min<uint32>(GHOST_SECONDS, uint32(bot->GetExactDist(&body) / GHOST_SPEED))
                            : GHOST_SECONDS;
        return;
    }
    if (now < mate.ghostSince + mate.ghostWay)
        return;

    mate.ghostSince = 0;
    bot->TeleportTo(body);
}

void EndHunt(uint32 lead, Fight& fight, char const* why)
{
    Player* leader = Find(fight.hunter);
    fight.hunter = 0;
    fight.hunting = false;
    fight.huntWaitSince = 0;
    fight.unreachable.clear();
    TofuAutonomousAlt::SetHunting(lead, false);  // releases the victim
    if (!leader)
        return;

    LOG_INFO("server.loading", "TofuElites: {} ends its hunt: {}.", leader->GetName(), why);
    TofuModes::OnHuntEnded(Low(leader));
    if (PlayerbotAI* botAI = GET_PLAYERBOT_AI(leader))
        botAI->ResetStrategies();
}

// Everyone to the flight master nearest the victim that the unit's faction can use, unless it is about as close already.
bool TravelTo(Player* victim, Player* leader, std::vector<Player*> const& online, bool onlyIfCloser)
{
    WorldPosition const position(victim);
    float const own = leader->GetMapId() == victim->GetMapId() ? leader->GetExactDist2d(victim)
                                                               : std::numeric_limits<float>::max();
    TravelMgr::FlightMasterInfo const* master =
        sTravelMgr.GetNearestRideableFlightMaster(leader->GetTeamId(), position);
    float const fromMaster = master ? position.GetExactDist2d(master->pos) : std::numeric_limits<float>::max();
    if (onlyIfCloser && own <= std::min(fromMaster, MAX_RIDE))
        return true;
    if (fromMaster > MAX_RIDE)
        return false;

    if (!leader->TeleportTo(master->pos))
        return false;
    for (Player* bot : online)
        if (bot != leader)
            bot->TeleportTo(master->pos);
    return true;
}

bool ClaimVictim(Fight& fight, Player* leader, std::vector<Player*> const& online)
{
    std::vector<Player*> victims;
    {
        std::shared_lock lock(*HashMapHolder<Player>::GetLock());
        for (auto const& [guid, player] : ObjectAccessor::GetPlayers())
            if (player && player->IsInWorld() && IsPlayedByHuman(player))
                victims.push_back(player);
    }
    std::erase_if(victims,
                  [&](Player* victim)
                  {
                      return fight.unreachable.contains(Low(victim)) ||
                             !TofuAutonomousAlt::IsGankVictim(leader, victim, false) ||
                             TofuAutonomousAlt::IsGankTargetTaken(leader, victim);
                  });
    std::shuffle(victims.begin(), victims.end(), RandomEngine::Instance());

    for (Player* victim : victims)
    {
        if (!TofuAutonomousAlt::ClaimGankTarget(leader, victim))
            continue;
        if (!TravelTo(victim, leader, online, true))
        {
            TofuAutonomousAlt::ReleaseGankTarget(Low(leader));
            fight.unreachable.insert(Low(victim));
            continue;
        }

        AreaTableEntry const* zone = sAreaTableStore.LookupEntry(victim->GetZoneId());
        LOG_INFO("server.loading", "TofuElites: {} and {} other(s) hunt {} in {}.", leader->GetName(), online.size() - 1,
                 victim->GetName(), zone ? zone->area_name[0] : "an unknown zone");
        return true;
    }
    return false;
}

void ApplyHuntStrategies(Player* leader)
{
    PlayerbotAI* botAI = GET_PLAYERBOT_AI(leader);
    for (char const* name : {"quest", "grind", "new rpg", "follow", "stay"})
        if (botAI->HasStrategy(name, BOT_STATE_NON_COMBAT))
            botAI->ChangeStrategy(std::string("-") + name, BOT_STATE_NON_COMBAT);
    for (BotState state : {BOT_STATE_COMBAT, BOT_STATE_NON_COMBAT})
        if (!botAI->HasStrategy("tofu gank", state))
            botAI->ChangeStrategy("+tofu gank", state);
}

void UpdateHunt(uint32 lead, Fight& fight, std::vector<Player*> const& online, uint32 now)
{
    // The party's leader keeps the unit's modes; a solo leads itself.
    Player* leader = nullptr;
    for (Player* bot : online)
        if (!bot->GetGroup() || bot->GetGroup()->IsLeader(bot->GetGUID()))
        {
            leader = bot;
            break;
        }
    if (!leader || !TofuAutonomousAlt::IsGanker(leader) || (fight.hunting && Low(leader) != fight.hunter))
    {
        if (fight.hunting)
            EndHunt(lead, fight, "its leader is gone");
        return;
    }

    if (!TofuModes::MayHunt(Low(leader)))
    {
        if (fight.hunting)
            EndHunt(lead, fight, "its hunting time is over");
        fight.huntWaitSince = 0;
        return;
    }

    bool const ready = std::all_of(online.begin(), online.end(), [](Player* bot) { return CanTravel(bot); });
    if (!fight.hunting)
    {
        if (!fight.huntWaitSince)
            fight.huntWaitSince = now;
        if (fight.lost || now >= fight.huntWaitSince + START_HUNT_SECONDS)
        {
            fight.huntWaitSince = 0;
            TofuModes::OnHuntEnded(Low(leader));
            return;
        }
        if (!ready || !fight.rallied)
            return;
        if (!ClaimVictim(fight, leader, online))
        {
            fight.huntWaitSince = 0;
            fight.unreachable.clear();
            TofuModes::OnHuntEnded(Low(leader));
            return;
        }
        fight.hunting = true;
        fight.hunter = Low(leader);
        TofuAutonomousAlt::SetHunting(lead, true);
        TofuModes::OnHuntStarted(Low(leader));
    }
    else
    {
        TofuAutonomousAlt::GankClaim const claim = TofuAutonomousAlt::GetGankClaim(lead);
        Player* victim = claim.victim ? ObjectAccessor::FindConnectedPlayer(claim.victim) : nullptr;
        if (fight.lost)
            return EndHunt(lead, fight, "it lost");
        if (claim.victim && fight.doneWith.contains(claim.victim.GetCounter()))
            return EndHunt(lead, fight, "it has had enough of its target");

        if (!victim || !TofuAutonomousAlt::IsGankPrey(leader, victim))
        {
            TofuAutonomousAlt::ReleaseGankTarget(lead);
            if (ready && !ClaimVictim(fight, leader, online))
                return EndHunt(lead, fight, "no targets left");
        }
        else if (ready && TofuAutonomousAlt::CanReachGankVictim(victim))
        {
            bool const tooFar =
                leader->GetMapId() != victim->GetMapId() || leader->GetExactDist2d(victim) > MAX_RIDE;
            if ((tooFar || claim.stuck) && TravelTo(victim, leader, online, false))
                TofuAutonomousAlt::SetGankRideStuck(lead, false);
        }
    }

    ApplyHuntStrategies(leader);
    sRandomPlayerbotMgr.TofuPostponeRandomizeAndTeleport(Low(leader), HUNT_TICK_SECONDS * 3 + MINUTE);
}

bool IsFresh(Player* bot, Player* first)
{
    if (!bot->IsAlive() || bot->GetHealthPct() < RALLY_HEALTH)
        return false;
    if (bot->getPowerType() == POWER_MANA && bot->GetPowerPct(POWER_MANA) < RALLY_MANA)
        return false;
    return bot == first || (bot->GetMapId() == first->GetMapId() && bot->IsWithinDistInMap(first, TOGETHER_RANGE));
}

void UpdateUnit(std::vector<uint32> const& members, uint32 now, bool huntTick)
{
    uint32 const lead = members.front();
    std::vector<Player*> online;
    bool anyone = false;
    bool moving = false;  // a member is between two places: the hunt waits for it
    for (uint32 guid : members)
        if (Player* bot = Find(guid))
        {
            anyone = true;
            if (IsOut(bot))
                online.push_back(bot);
            else if (bot->IsBeingTeleported())
                moving = true;
        }

    if (!anyone)
    {
        // Its session is over: everything it counted starts anew.
        auto const it = g_Fights.find(lead);
        if (it == g_Fights.end())
            return;
        TofuAutonomousAlt::SetHunting(lead, false);
        std::unique_lock lock(g_Mutex);
        g_Fights.erase(it);
        for (uint32 guid : members)
            g_Mates.erase(guid);
        return;
    }
    if (online.empty())
    {
        auto const it = g_Fights.find(lead);
        if (huntTick && !moving && it != g_Fights.end() && it->second.hunting)
            EndHunt(lead, it->second, "it is busy elsewhere");
        return;
    }

    // What map threads read is changed on copies and written back at the end.
    Fight& fight = g_Fights.try_emplace(lead).first->second;
    ObjectGuid foe = fight.foe;
    bool rallied = fight.rallied;
    bool lost = fight.lost;
    bool healerAlive = false;

    std::vector<Player*> enemies;
    bool allAlive = true;
    for (Player* bot : online)
    {
        if (bot->IsAlive())
        {
            AddEnemies(bot, enemies);
            healerAlive |= JobOf(Low(bot)) == Job::HEALER;
        }
        else
            allAlive = false;

        std::unique_lock lock(g_Mutex);
        Mate& mate = g_Mates[Low(bot)];
        if (bot->IsAlive())
        {
            mate.dead = false;
            mate.ghostSince = 0;
            continue;
        }
        if (!mate.dead)  // its death was not seen, for example before a restart
        {
            mate.dead = true;
            mate.diedAt = now;
        }
    }

    // One enemy at a time for everyone; the last one stays the target for a while after the fight.
    if (!enemies.empty())
    {
        if (std::none_of(enemies.begin(), enemies.end(), [&](Player* enemy) { return enemy->GetGUID() == foe; }))
            foe = enemies.front()->GetGUID();
        fight.foeSeen = now;
    }
    else if (foe)
    {
        Player* enemy = ObjectAccessor::FindConnectedPlayer(foe);
        if (lost || !enemy || now >= fight.foeSeen + FOE_SECONDS || fight.doneWith.contains(foe.GetCounter()) ||
            !enemy->IsAlive() || TofuTemperament::IsHardcore(enemy))
            foe.Clear();
    }

    // After a fight the unit gathers and heals.
    Player* first = online.front();
    bool const fresh = std::all_of(online.begin(), online.end(), [first](Player* bot) { return IsFresh(bot, first); });
    if (fresh)
        rallied = true;
    else if (!enemies.empty() || !allAlive)
    {
        rallied = false;
        fight.rallySince = now;
    }
    else if (!rallied && now >= fight.rallySince + RALLY_SECONDS)
        rallied = true;

    // Lost: when nobody fights any more, everyone goes to another zone, the dead revived.
    if (lost && !fight.left && enemies.empty())
    {
        fight.left = true;
        for (Player* bot : online)
            TofuTemperament::Leave(Low(bot), bot->GetZoneId());
        LOG_INFO("server.loading", "TofuElites: the unit of {} has lost and leaves the zone.", first->GetName());
    }
    else if (lost && fight.left && allAlive)
    {
        lost = false;
        fight.left = false;
        rallied = true;
    }

    {
        std::unique_lock lock(g_Mutex);
        fight.foe = foe;
        fight.rallied = rallied;
        fight.lost = lost;
        fight.healerAlive = healerAlive;
    }

    for (Player* bot : online)
    {
        if (bot->IsAlive())
            continue;
        if (lost)
            continue;
        if (bot->isResurrectRequested())
        {
            if (!bot->HasCorpseReclaimDelay())
                bot->ResurectUsingRequestData();
            continue;
        }
        Mate mate;
        {
            std::shared_lock lock(g_Mutex);
            mate = g_Mates[Low(bot)];
        }
        BringGhostToBody(bot, mate, now);
        std::unique_lock lock(g_Mutex);
        g_Mates[Low(bot)] = mate;
    }

    if (huntTick && !moving && (allAlive || fight.hunting))
        UpdateHunt(lead, fight, online, now);
}
}  // namespace

void UpdateFights(uint32 diff)
{
    static uint32 passed = 0;
    static uint32 seconds = 0;
    passed += diff;
    if (passed < TICK_MS)
        return;
    passed = 0;
    if (!TofuTemperament::Enabled() || Units().empty())
        return;

    CountKills();
    bool const huntTick = ++seconds % HUNT_TICK_SECONDS == 0 && TofuModes::Enabled();
    uint32 const now = Now();
    for (auto const& [unit, members] : Units())
        UpdateUnit(members, now, huntTick);
}

void RecordKill(uint32 killer, uint32 killed)
{
    if (!IsElite(killer) && !IsElite(killed))
        return;
    std::unique_lock lock(g_Mutex);
    g_NewKills.push_back({killer, killed});
}

void RecordDeath(uint32 guid)
{
    std::unique_lock lock(g_Mutex);
    Mate& mate = g_Mates[guid];
    mate.dead = true;
    mate.diedAt = Now();
    mate.ghostSince = 0;
}

bool IsDoneWith(uint32 guid, uint32 target)
{
    uint32 const lead = LeadOf(guid);
    std::shared_lock lock(g_Mutex);
    auto const it = g_Fights.find(lead);
    return it != g_Fights.end() && it->second.doneWith.contains(target);
}

bool KeepsLying(Player* bot)
{
    if (!bot || !IsElite(Low(bot)))
        return false;

    uint32 const lead = LeadOf(Low(bot));
    std::shared_lock lock(g_Mutex);
    auto const fight = g_Fights.find(lead);
    auto const mate = g_Mates.find(Low(bot));
    if (fight == g_Fights.end() || mate == g_Mates.end() || !mate->second.dead)
        return false;
    return fight->second.lost || (fight->second.healerAlive && Now() < mate->second.diedAt + HEALER_SECONDS);
}

bool RevivesItself(Player* bot)
{
    if (!bot || !IsElite(Low(bot)) || !TofuTemperament::Enabled() || !IsOut(bot))
        return false;

    std::shared_lock lock(g_Mutex);
    auto const mate = g_Mates.find(Low(bot));
    return mate == g_Mates.end() || !mate->second.dead || Now() < mate->second.diedAt + REVIVE_SECONDS;
}

bool WaitsToAccept(Player* bot)
{
    return bot && IsElite(Low(bot)) && TofuTemperament::Enabled() && IsOut(bot) && bot->HasCorpseReclaimDelay();
}

bool IsRallied(Player* bot)
{
    if (!bot || !IsElite(Low(bot)))
        return true;

    uint32 const lead = LeadOf(Low(bot));
    std::shared_lock lock(g_Mutex);
    auto const it = g_Fights.find(lead);
    return it == g_Fights.end() || it->second.rallied;
}

ObjectGuid FoeOf(Player* bot)
{
    if (!bot || !IsElite(Low(bot)))
        return ObjectGuid::Empty;

    uint32 const lead = LeadOf(Low(bot));
    std::shared_lock lock(g_Mutex);
    auto const it = g_Fights.find(lead);
    return it != g_Fights.end() ? it->second.foe : ObjectGuid::Empty;
}
}  // namespace TofuElites
