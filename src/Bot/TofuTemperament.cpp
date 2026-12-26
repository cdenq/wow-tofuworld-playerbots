/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuTemperament.h"

#include "Config.h"
#include "GameTime.h"
#include "Log.h"
#include "Map.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "PlayerbotAIConfig.h"
#include "Playerbots.h"
#include "Random.h"
#include "RandomPlayerbotMgr.h"
#include "StringConvert.h"
#include "Tokenize.h"
#include "TofuAutonomousAlt.h"
#include "TofuEliteFights.h"
#include "TofuElites.h"
#include "TofuPopulation.h"

#include <algorithm>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

namespace TofuTemperament
{
namespace
{
constexpr float THREAT_RANGE = 30.0f;         // a character this close makes a bot run that is afraid of it
constexpr float SAFE_RANGE = 45.0f;           // farther away it stops running
constexpr float FIGHT_RANGE = 80.0f;          // players it fights that are farther away do not count
constexpr float GREET_RANGE = 12.0f;
constexpr uint32 RUN_SECONDS = 20;            // the longest run from a character that does not attack
constexpr float ELITE_BREAK_HEALTH = 35.0f;    // an elite below this breaks off a fight with players
constexpr float ELITE_RETURN_HEALTH = 70.0f;   // and fights on from here
constexpr float ELITE_FINISH_HEALTH = 15.0f;   // but not while its enemy is this close to dead
constexpr uint32 ELITE_BREAK_SECONDS = 15;     // the longest try to get away; then it turns and fights
constexpr uint32 ELITE_BREAK_PAUSE_SECONDS = 30;
constexpr uint32 RUN_PAUSE_SECONDS = 60;      // then it goes back to what it did, that character near or not
constexpr uint32 GREET_BOT_SECONDS = 1800;    // one bot to one character
constexpr uint32 GREET_PLAYER_SECONDS = 60;   // all bots to one character
constexpr uint32 DEATH_WINDOW_SECONDS = 600;  // MAX_CREATURE_DEATHS in this time: another zone, without a roll
constexpr uint32 MAX_CREATURE_DEATHS = 3;

constexpr char const* DISPOSITION_NAMES[DISPOSITION_COUNT] = {"passive",   "defensive",  "fearful",
                                                              "honorable", "aggressive", "foolhardy"};
constexpr char const* NERVE_NAMES[NERVE_COUNT] = {"stalwart", "skittish", "calculating"};
constexpr char const* TENACITY_NAMES[TENACITY_COUNT] = {"stubborn", "steady", "flighty"};

using Lines = std::vector<std::string>;
Lines const PASSIVE_LINES = {"I'm not looking for a fight. Safe travels!", "No quarrel here, friend. Be well.",
                             "Just passing through. I wish you luck.", "Peace to you. I have my own work to do."};
Lines const DEFENSIVE_LINES = {"I won't start anything, but I will finish it.", "Keep your blade sheathed and so will I.",
                               "Leave me be and we'll both have a good day.", "I only fight those who fight me."};
Lines const FEARFUL_LINES = {"Get away from me!", "Stay back! I mean it!", "No, no, no. Not today!",
                             "Please, just leave me alone!"};
Lines const OUTMATCHED_LINES = {"You're too strong for me. Another time!", "I know when I'm outmatched!",
                                "Come back when I've had more practice!", "Not a chance I'm fighting you!"};

struct Settings
{
    bool enabled = false;
    uint32 levelCap = 10;
    std::vector<double> normalWeights;
    std::vector<double> gankerWeights;
    std::vector<double> nerveWeights;
    std::vector<double> tenacityWeights;
    float nerveHealth = 30.0f;
    uint32 appetiteMin = 1;
    uint32 appetiteMax = 3;
    bool speak = true;
};

struct Bot
{
    Disposition disposition = Disposition::PASSIVE;
    Nerve nerve = Nerve::STALWART;
    Tenacity tenacity = Tenacity::STEADY;
    uint32 appetite = 2;
    bool parity = false;  // starts fights only with its exact level (elites)

    // Running (map thread of the bot).
    bool shyRunning = false;    // from a character that came near
    bool nerveRunning = false;  // in a fight, at low health
    uint32 runSince = 0;
    uint32 runPauseUntil = 0;

    std::unordered_map<uint32, uint32> kills;        // victim -> count this session
    std::unordered_map<uint32, uint32> lastKill;     // victim -> unix time
    std::unordered_map<uint32, uint32> comebacks;    // killer (0: a monster or the world) -> count this session
    std::unordered_map<uint32, uint32> greeted;      // character -> unix time
    std::vector<uint32> creatureDeaths;              // unix times
    uint32 killer = 0;                               // of the death being handled
    bool revivesHere = false;
};

Settings g_Settings;  // written once, before any bot exists

std::shared_mutex g_Mutex;
std::unordered_map<uint32, Bot> g_Bots;
std::unordered_map<uint32, uint32> g_PlayerGreeted;  // character -> unix time of the last line any bot said to it
std::vector<Death> g_Deaths;

uint32 Now() { return static_cast<uint32>(GameTime::GetGameTime().count()); }

uint32 Low(Player const* player) { return player->GetGUID().GetCounter(); }

int32 LevelDiff(Player const* bot, Player const* target)
{
    return static_cast<int32>(target->GetLevel()) - static_cast<int32>(bot->GetLevel());
}

bool IsClient(Player* player) { return IsRealPlayer(player) || IsSelfBot(player); }

bool HasPlayerMaster(Player* bot)
{
    PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot);
    return botAI && botAI->HasGameClientMaster();
}

std::vector<double> ReadWeights(char const* key, char const* fallback, uint32 count)
{
    auto const parse = [count](std::string const& text)
    {
        std::vector<double> weights;
        for (std::string_view token : Acore::Tokenize(text, ',', true))
        {
            std::size_t const first = token.find_first_not_of(' ');
            std::size_t const last = token.find_last_not_of(' ');
            Optional<uint32> value;
            if (first != std::string_view::npos)
                value = Acore::StringTo<uint32>(token.substr(first, last - first + 1));
            if (!value)
                return std::vector<double>();
            weights.push_back(*value);
        }
        if (weights.size() != count || std::all_of(weights.begin(), weights.end(), [](double w) { return w <= 0.0; }))
            weights.clear();
        return weights;
    };

    std::string const name = std::string("Playerbots.TofuTemperament.") + key;
    std::vector<double> weights = parse(sConfigMgr->GetOption<std::string>(name, fallback));
    if (weights.empty())
    {
        LOG_ERROR("server.loading", "TofuTemperament: {} needs {} numbers, not all 0; using {}.", name, count, fallback);
        weights = parse(fallback);
    }
    return weights;
}

std::mt19937& Rng()
{
    static std::mt19937 rng(std::random_device{}());  // world thread
    return rng;
}

// A copy of the bot's rolled traits; the maps of the copy are not filled.
bool GetTraits(uint32 guid, Bot& out)
{
    std::shared_lock lock(g_Mutex);
    auto const it = g_Bots.find(guid);
    if (it == g_Bots.end())
        return false;

    Bot const& bot = it->second;
    out.disposition = bot.disposition;
    out.nerve = bot.nerve;
    out.tenacity = bot.tenacity;
    out.appetite = bot.appetite;
    out.parity = bot.parity;
    out.shyRunning = bot.shyRunning;
    out.nerveRunning = bot.nerveRunning;
    out.runSince = bot.runSince;
    out.runPauseUntil = bot.runPauseUntil;
    return true;
}

bool CanAct(Player* bot)
{
    return bot->IsInWorld() && bot->IsAlive() && !bot->IsInFlight() && !bot->InBattleground() && !bot->InArena() &&
           !bot->InBattlefield() && !bot->GetMap()->Instanceable() &&
           !sPlayerbotAIConfig.IsPvpProhibited(bot->GetZoneId(), bot->GetAreaId());
}

// Enemy characters the bot sees within `range`: another team, alive, no GM, not in its guild or group.
bool IsEnemyInRange(Player* bot, Player* other, float range)
{
    return other && other != bot && other->IsInWorld() && other->IsAlive() && !other->IsGameMaster() &&
           other->GetTeamId() != bot->GetTeamId() && !other->IsInFlight() && bot->IsWithinDist(other, range) &&
           !(bot->GetGuildId() && bot->GetGuildId() == other->GetGuildId()) &&
           !(bot->GetGroup() && bot->GetGroup() == other->GetGroup()) && bot->CanSeeOrDetect(other);
}

// The nearest enemy character `accept` takes. A bot that is not flagged is no danger; a player always may be.
template <typename Accept>
Player* FindEnemy(Player* bot, float range, Accept accept)
{
    Player* nearest = nullptr;
    float nearestDistance = range;
    for (auto const& ref : bot->GetMap()->GetPlayers())
    {
        Player* other = ref.GetSource();
        if (!IsEnemyInRange(bot, other, range) || !accept(other) || (!other->IsPvP() && !IsClient(other)))
            continue;

        float const distance = bot->GetDistance(other);
        if (!nearest || distance < nearestDistance)
        {
            nearest = other;
            nearestDistance = distance;
        }
    }
    return nearest;
}

// The nearest character the disposition runs from.
Player* FindThreat(Player* bot, Disposition disposition, float range)
{
    return FindEnemy(bot, range,
                     [bot, disposition](Player* other) { return RunsFrom(disposition, LevelDiff(bot, other)); });
}

// Elites share a guild across the factions, and still fight the other side.
bool AreRivalElites(Player* bot, Player* other)
{
    return bot->GetTeamId() != other->GetTeamId() && TofuElites::IsElite(Low(bot)) && TofuElites::IsElite(Low(other));
}

// Says a line to a player's character, at most once per bot and character, and per character, in the greet times.
bool SpeakTo(Player* bot, Player* target, Lines const& lines)
{
    if (!g_Settings.speak || !IsClient(target))
        return false;

    uint32 const now = Now();
    uint32 const character = Low(target);
    {
        std::unique_lock lock(g_Mutex);
        auto const it = g_Bots.find(Low(bot));
        if (it == g_Bots.end())
            return false;
        uint32& byBot = it->second.greeted[character];
        uint32& byAll = g_PlayerGreeted[character];
        if ((byBot && now < byBot + GREET_BOT_SECONDS) || (byAll && now < byAll + GREET_PLAYER_SECONDS))
            return false;
        byBot = now;
        byAll = now;
    }

    // Universal, so the other faction can read it.
    bot->Say(lines[urand(0, lines.size() - 1)], LANG_UNIVERSAL);
    return true;
}
}  // namespace

void Load()
{
    static bool loaded = false;
    if (loaded)
        return;
    loaded = true;

    Settings& settings = g_Settings;
    settings.enabled = sConfigMgr->GetOption<bool>("Playerbots.TofuTemperament.Enable", false);
    if (settings.enabled && !TofuPopulation::Enabled())
    {
        LOG_ERROR("server.loading", "TofuTemperament: needs Playerbots.TofuPopulation.Enable = 1; it stays off.");
        settings.enabled = false;
    }

    settings.levelCap = sConfigMgr->GetOption<uint32>("Playerbots.TofuTemperament.LevelCap", 10);
    settings.normalWeights = ReadWeights("NormalWeights", "25,25,15,15,15,5", DISPOSITION_COUNT);
    settings.gankerWeights = ReadWeights("GankerWeights", "0,0,15,25,45,15", DISPOSITION_COUNT);
    settings.nerveWeights = ReadWeights("NerveWeights", "20,20,60", NERVE_COUNT);
    settings.tenacityWeights = ReadWeights("TenacityWeights", "1,1,1", TENACITY_COUNT);
    settings.nerveHealth = sConfigMgr->GetOption<float>("Playerbots.TofuTemperament.NerveHealthPct", 30.0f);
    uint32 const appetiteMin = sConfigMgr->GetOption<uint32>("Playerbots.TofuTemperament.AppetiteMin", 1);
    uint32 const appetiteMax = sConfigMgr->GetOption<uint32>("Playerbots.TofuTemperament.AppetiteMax", 3);
    settings.appetiteMin = std::max<uint32>(1, appetiteMin);
    settings.appetiteMax = std::max(settings.appetiteMin, appetiteMax);
    settings.speak = sConfigMgr->GetOption<bool>("Playerbots.TofuTemperament.Speak", true);

    LOG_INFO("server.loading", "TofuTemperament: {} (level cap {}).", settings.enabled ? "enabled" : "disabled",
             settings.levelCap);
}

bool Enabled() { return g_Settings.enabled; }

uint32 LevelCap() { return g_Settings.levelCap; }

bool Applies(Player* bot)
{
    if (!g_Settings.enabled || !bot)
        return false;
    {
        std::shared_lock lock(g_Mutex);
        if (!g_Bots.contains(Low(bot)))
            return false;
    }
    return !IsClient(bot) && !HasPlayerMaster(bot);
}

bool HasHadEnough(Player* bot, ObjectGuid target)
{
    if (!Applies(bot))
        return false;
    if (TofuElites::IsElite(Low(bot)))
        return TofuElites::IsDoneWith(Low(bot), target.GetCounter());

    std::shared_lock lock(g_Mutex);
    auto const it = g_Bots.find(Low(bot));
    if (it == g_Bots.end())
        return false;

    auto const kills = it->second.kills.find(target.GetCounter());
    return kills != it->second.kills.end() && kills->second >= it->second.appetite;
}

bool IsHardcore(Player* player)
{
    if (TofuAutonomousAlt::IsHardcorePlayer(Low(player)) || TofuAutonomousAlt::IsHardcore(player))
        return true;

    // mod-autonomous-altbots fills that list every few seconds, and only while gankers are on: ask mod-challenge-modes'
    // own setting too (0 = Hardcore). Only for characters with a client: reading it gives a bot a settings row.
    return IsClient(player) && player->GetPlayerSetting("mod-challenge-modes", 0).value;
}

bool IsPrey(Player* bot, Player* target)
{
    if (!g_Settings.enabled || !bot || !target)
        return true;

    if (bot->GetGuildId() && bot->GetGuildId() == target->GetGuildId() && !AreRivalElites(bot, target))
        return false;

    int32 const diff = LevelDiff(bot, target);
    if (!WithinLevelCap(diff, g_Settings.levelCap))
        return false;

    Bot self;
    if (!Applies(bot) || !GetTraits(Low(bot), self))
        return true;

    if (!Attacks(self.disposition, diff, self.parity) || HasHadEnough(bot, target->GetGUID()))
        return false;

    // Every bot is honorable toward a Hardcore character, and a Hardcore bot is never a target. An elite neither hunts nor
    // attacks one.
    if (IsHardcore(target))
        return !self.parity && IsClient(target) && Attacks(Disposition::HONORABLE, diff);

    return true;
}

bool MayStartFight(Player* bot, Player* target)
{
    if (!g_Settings.enabled || !bot || !target)
        return true;

    if (!IsPrey(bot, target))
        return false;
    if (!Applies(bot))
        return true;

    uint32 const cooldown = TofuAutonomousAlt::GetGankSettings().victimCooldownMs / IN_MILLISECONDS;
    std::shared_lock lock(g_Mutex);
    auto const it = g_Bots.find(Low(bot));
    if (it == g_Bots.end())
        return true;

    auto const last = it->second.lastKill.find(Low(target));
    return last == it->second.lastKill.end() || Now() >= last->second + cooldown;
}

bool UpdateRunning(Player* bot)
{
    if (!Applies(bot) || !CanAct(bot))
        return false;

    uint32 const guid = Low(bot);
    Bot self;
    if (!GetTraits(guid, self))
        return false;

    uint32 const now = Now();
    bool shy = self.shyRunning;
    bool nerve = self.nerveRunning;
    uint32 since = self.runSince;
    uint32 pause = self.runPauseUntil;
    Player* speakTo = nullptr;

    // The healthiest player it fights, a pet's owner included.
    float enemyHealth = 0.0f;
    bool fights = false;
    for (auto const& [enemyGuid, ref] : bot->GetCombatManager().GetPvPCombatRefs())
    {
        Unit* other = ref->GetOther(bot);
        Player* enemy = other ? other->GetCharmerOrOwnerPlayerOrPlayerItself() : nullptr;
        if (!enemy || enemy == bot || !enemy->IsAlive() || !bot->IsWithinDist(enemy, FIGHT_RANGE))
            continue;
        fights = true;
        enemyHealth = std::max(enemyHealth, enemy->GetHealthPct());
    }

    if (fights)
    {
        float const health = bot->GetHealthPct();
        if (self.parity)
        {
            // An elite breaks off to heal, and turns to fight again when it cannot get away.
            if (!nerve && health < ELITE_BREAK_HEALTH && enemyHealth > ELITE_FINISH_HEALTH && now >= pause)
            {
                nerve = true;
                since = now;
            }
            else if (nerve && (health >= ELITE_RETURN_HEALTH || now >= since + ELITE_BREAK_SECONDS))
            {
                nerve = false;
                pause = now + ELITE_BREAK_PAUSE_SECONDS;
            }
        }
        else
        {
            // It keeps running while hit until its health is low; then its nerve decides.
            nerve = NerveRuns(self.nerve, nerve, health, enemyHealth, g_Settings.nerveHealth);
            if (health < g_Settings.nerveHealth)
                shy = false;
        }
    }
    else
    {
        nerve = false;
        if (bot->IsInCombat())
            shy = false;  // a monster; let it fight
        else if (shy)
        {
            if (now >= since + RUN_SECONDS || !FindThreat(bot, self.disposition, SAFE_RANGE))
            {
                shy = false;
                pause = now + RUN_PAUSE_SECONDS;
            }
        }
        else if (now >= pause && (self.disposition == Disposition::FEARFUL || self.disposition == Disposition::AGGRESSIVE))
        {
            if (Player* threat = FindThreat(bot, self.disposition, THREAT_RANGE))
            {
                shy = true;
                since = now;
                speakTo = threat;
            }
        }
    }

    if (shy != self.shyRunning || nerve != self.nerveRunning || since != self.runSince || pause != self.runPauseUntil)
    {
        std::unique_lock lock(g_Mutex);
        if (auto const it = g_Bots.find(guid); it != g_Bots.end())
        {
            it->second.shyRunning = shy;
            it->second.nerveRunning = nerve;
            it->second.runSince = since;
            it->second.runPauseUntil = pause;
        }
    }

    if (speakTo)
        SpeakTo(bot, speakTo, self.disposition == Disposition::FEARFUL ? FEARFUL_LINES : OUTMATCHED_LINES);

    return shy || nerve;
}

bool GreetNearbyPlayer(Player* bot)
{
    if (!g_Settings.speak || !Applies(bot) || !CanAct(bot) || bot->IsInCombat())
        return false;

    Bot self;
    if (!GetTraits(Low(bot), self))
        return false;
    if (self.disposition != Disposition::PASSIVE && self.disposition != Disposition::DEFENSIVE)
        return false;

    for (auto const& ref : bot->GetMap()->GetPlayers())
    {
        Player* other = ref.GetSource();
        if (other && IsClient(other) && IsEnemyInRange(bot, other, GREET_RANGE))
            return SpeakTo(bot, other, self.disposition == Disposition::PASSIVE ? PASSIVE_LINES : DEFENSIVE_LINES);
    }
    return false;
}

Player* NearestEnemy(Player* bot, float range)
{
    return FindEnemy(bot, range, [](Player*) { return true; });
}

void OnKill(Player* killer, Player* killed)
{
    if (!g_Settings.enabled || !killer || !killed || killer == killed || killer->InBattleground() || killer->InArena())
        return;

    uint32 const victim = Low(killed);
    TofuElites::RecordKill(Low(killer), victim);

    std::unique_lock lock(g_Mutex);
    if (auto const it = g_Bots.find(Low(killer)); it != g_Bots.end())
    {
        ++it->second.kills[victim];
        it->second.lastKill[victim] = Now();
    }
    if (auto const it = g_Bots.find(victim); it != g_Bots.end())
        it->second.killer = Low(killer);
}

void OnKilledByCreature(Player* killed)
{
    if (!g_Settings.enabled || !killed)
        return;

    std::unique_lock lock(g_Mutex);
    if (auto const it = g_Bots.find(Low(killed)); it != g_Bots.end())
        it->second.killer = 0;
}

void OnDied(Player* player)
{
    if (!g_Settings.enabled || !player)
        return;

    // Left over when the bot came back from its last death by itself.
    TakeRevivesHere(Low(player));

    if (!Applies(player) || (player->GetGroup() && !TofuElites::InUnitGroup(player)) || player->InBattleground() || player->InArena() ||
        player->InBattlefield() || player->GetMap()->Instanceable())
        return;

    uint32 const now = Now();
    uint32 const guid = Low(player);
    bool const elite = TofuElites::IsElite(guid);
    if (elite)
        TofuElites::RecordDeath(guid);
    uint32 const roll = urand(0, 99);

    std::unique_lock lock(g_Mutex);
    auto const it = g_Bots.find(guid);
    if (it == g_Bots.end())
        return;

    Bot& self = it->second;
    uint32 const killer = self.killer;
    self.killer = 0;
    self.shyRunning = false;
    self.nerveRunning = false;

    // An elite unit counts its own deaths to players (TofuEliteFights) and comes back by itself.
    AfterDeath outcome =
        elite ? AfterDeath::CONTINUE : AfterDeathOutcome(self.tenacity, self.comebacks[killer], roll);
    if (!killer)
    {
        std::erase_if(self.creatureDeaths, [now](uint32 time) { return now >= time + DEATH_WINDOW_SECONDS; });
        self.creatureDeaths.push_back(now);
        if (self.creatureDeaths.size() >= MAX_CREATURE_DEATHS)
        {
            self.creatureDeaths.clear();
            outcome = AfterDeath::RELOCATE;
        }
    }

    self.revivesHere = outcome == AfterDeath::CONTINUE;
    if (outcome == AfterDeath::CONTINUE)
        ++self.comebacks[killer];
    else
        g_Deaths.push_back({guid, outcome, player->GetZoneId(), now});
}

void Roll(Player* bot)
{
    if (!g_Settings.enabled || !bot)
        return;

    uint32 const guid = Low(bot);
    if (!TofuPopulation::BracketTop(guid))
        return;

    std::vector<double> const* weights = &g_Settings.normalWeights;
    if (TofuPopulation::HasRole(guid, TofuPopulation::Role::GANKER) ||
        TofuPopulation::HasRole(guid, TofuPopulation::Role::ASSASSIN))
        weights = &g_Settings.gankerWeights;

    Bot self;
    self.disposition = static_cast<Disposition>(PickWeighted(*weights, 0, Rng()));
    self.nerve = static_cast<Nerve>(PickWeighted(g_Settings.nerveWeights, 0, Rng()));
    self.tenacity = static_cast<Tenacity>(PickWeighted(g_Settings.tenacityWeights, 1, Rng()));
    self.appetite = urand(g_Settings.appetiteMin, g_Settings.appetiteMax);

    // An elite never runs, and its unit's traits are fixed.
    if (TofuElites::Traits traits; TofuElites::GetTraits(guid, traits))
    {
        self.parity = true;
        self.disposition = traits.aggressive ? Disposition::AGGRESSIVE : Disposition::DEFENSIVE;
        self.nerve = Nerve::STALWART;
        self.tenacity = traits.tenacity;
        self.appetite = traits.appetite;
    }

    std::unique_lock lock(g_Mutex);
    g_Bots[guid] = std::move(self);
}

bool ApplyPvPFlag(Player* bot)
{
    // Never the character of a player who logged in to a random bot's account.
    if (!bot || !bot->GetSession() || !bot->GetSession()->IsHeadless())
        return false;

    Bot self;
    if (!g_Settings.enabled || !GetTraits(Low(bot), self))
    {
        // The core keeps this character flag in the database; a bot has it only from here.
        if (bot->HasPlayerFlag(PLAYER_FLAGS_IN_PVP))
            bot->RemovePlayerFlag(PLAYER_FLAGS_IN_PVP);
        return false;
    }

    if (self.disposition == Disposition::PASSIVE)
    {
        if (bot->HasPlayerFlag(PLAYER_FLAGS_IN_PVP))
        {
            bot->RemovePlayerFlag(PLAYER_FLAGS_IN_PVP);
            // Enemy territory flags everyone; a fight keeps its own timer.
            if (bot->IsPvP() && !bot->pvpInfo.IsHostile && !bot->pvpInfo.EndTimer && !bot->IsInCombat())
                bot->UpdatePvP(false, true);
        }
        return true;
    }

    if (!bot->HasPlayerFlag(PLAYER_FLAGS_IN_PVP))
        bot->SetPlayerFlag(PLAYER_FLAGS_IN_PVP);
    if (!bot->IsPvP() || bot->pvpInfo.EndTimer)
        bot->UpdatePvP(true, true);
    return true;
}

uint32 ZoneLowestLevel(uint32 zoneId)
{
    auto const it = sPlayerbotAIConfig.ZoneBrackets.find(zoneId);
    return it != sPlayerbotAIConfig.ZoneBrackets.end() ? it->second.first : 0;
}

void Leave(uint32 guid, uint32 zoneId)
{
    std::unique_lock lock(g_Mutex);
    g_Deaths.push_back({guid, AfterDeath::RELOCATE, zoneId, Now()});
}

std::vector<Death> TakeDeaths()
{
    std::unique_lock lock(g_Mutex);
    std::vector<Death> deaths;
    deaths.swap(g_Deaths);
    return deaths;
}

bool TakeRevivesHere(uint32 guid)
{
    std::unique_lock lock(g_Mutex);
    auto const it = g_Bots.find(guid);
    if (it == g_Bots.end() || !it->second.revivesHere)
        return false;

    it->second.revivesHere = false;
    return true;
}

std::string Describe(uint32 guid)
{
    Bot self;
    if (!g_Settings.enabled || !GetTraits(guid, self))
        return "";

    std::string const unit = TofuElites::Describe(guid);
    return Acore::StringFormat("{}{}, {}, {}, appetite {}{}", DISPOSITION_NAMES[static_cast<uint32>(self.disposition)],
                               self.parity ? " (own level only)" : "",
                               NERVE_NAMES[static_cast<uint32>(self.nerve)],
                               TENACITY_NAMES[static_cast<uint32>(self.tenacity)], self.appetite,
                               unit.empty() ? "" : "; " + unit);
}
}  // namespace TofuTemperament
