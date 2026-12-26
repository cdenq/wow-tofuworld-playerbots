/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuPopulation.h"

#include "CharacterCache.h"
#include "Config.h"
#include "DatabaseEnv.h"
#include "GameTime.h"
#include "Guild.h"
#include "GuildMgr.h"
#include "Log.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "PlayerbotAIConfig.h"
#include "PlayerbotGuildMgr.h"
#include "PlayerbotsDatabase.h"
#include "Random.h"
#include "TofuAutonomousAlt.h"
#include "TofuElites.h"
#include "TofuGearTiers.h"

#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <tuple>
#include <unordered_map>

namespace TofuPopulation
{
namespace
{
constexpr uint32 MAX_TICK_SECONDS = 120;         // a longer gap between two updates is not play time
constexpr uint32 TOP_SAVE_SECONDS = 300;         // how much play time at 80 may be lost in a crash
constexpr uint32 GUILD_CHECK_SECONDS = 60;
constexpr uint32 STATUS_LOG_SECONDS = 30 * MINUTE;
constexpr char const* ROLE_NAMES[ROLE_COUNT] = {"normal", "ganker", "assassin", "roleplayer", "elite", "adventurer"};

struct Settings
{
    bool enabled = false;
    Shares shares;
    uint32 onlinePct = 50;
    uint32 sessionMin = 60 * MINUTE;
    uint32 sessionMax = 240 * MINUTE;
    uint32 topStay = 120 * MINUTE;
    std::string roleplayerGuild;
    std::string eliteGuild;
};

struct Bot
{
    Place place;
    uint8 team = 0;
    bool deathKnight = false;
    uint32 gearTier = 0;
    uint32 slot = NO_SLOT;  // the bot of the other faction with the same place and slot is its twin
    uint32 run = 0;         // how often it started over in this place; 0: not yet
    uint32 runStart = 0;
    uint32 topPlayed = 0;  // seconds

    // Not stored.
    uint32 topSaved = 0;
    uint8 level = 1;
    uint32 sessionLeft = 0;  // seconds, runs only while the bot is online
    uint32 lastOnline = 0;
    bool checkRestart = true;
};

Settings g_Settings;  // written once, before any bot exists

// The world thread writes g_Bots and the guild IDs, under the lock, and reads them without it. Map threads read a bot's
// place, gear tier, and the guild IDs under the lock.
std::shared_mutex g_Mutex;
std::unordered_map<uint32, Bot> g_Bots;
std::vector<uint32> g_LeftOver;  // characters without a place; world thread only
uint32 g_RoleplayerGuildId = 0;
uint32 g_EliteGuildId = 0;

bool g_Prepared = false;
uint32 g_Restarts = 0;  // since the last status line
uint32 g_Logouts = 0;

uint32 Now() { return static_cast<uint32>(GameTime::GetGameTime().count()); }

ObjectGuid PlayerGuid(uint32 guid) { return ObjectGuid::Create<HighGuid::Player>(guid); }

std::mt19937& Rng()
{
    static std::mt19937 rng(std::random_device{}());
    return rng;
}

bool HasTwins() { return g_Settings.shares.perFaction > 0; }

uint32 RollGearTier(Bot const& bot)
{
    if (HasTwins())
        return TofuGearTiers::TierFromGuid(TwinHash(bot.place, bot.slot, bot.run));

    std::vector<uint32> const weights = TofuGearTiers::Weights();
    uint32 sum = 0;
    for (uint32 weight : weights)
        sum += weight;
    if (!sum)
        return 1;

    uint32 roll = urand(0, sum - 1);
    for (std::size_t i = 0; i < weights.size(); ++i)
    {
        if (roll < weights[i])
            return static_cast<uint32>(i) + 1;
        roll -= weights[i];
    }
    return static_cast<uint32>(weights.size());
}

std::string RowSql(uint32 guid, Bot const& bot)
{
    return Acore::StringFormat(
        "REPLACE INTO playerbots_tofu_population "
        "(guid, role, bracket_low, bracket_high, gear_tier, slot, run, run_start, top_played) "
        "VALUES ({}, {}, {}, {}, {}, {}, {}, {}, {})",
        guid, uint32(bot.place.role), uint32(bot.place.low), uint32(bot.place.high), bot.gearTier, bot.slot, bot.run,
        bot.runStart, bot.topPlayed);
}

void Save(uint32 guid, Bot& bot)
{
    PlayerbotsDatabase.Execute(RowSql(guid, bot));
    bot.topSaved = bot.topPlayed;
}

bool AreTwins(Bot const& a, Bot const& b)
{
    return HasTwins() && a.slot != NO_SLOT && a.team != b.team && a.slot == b.slot && a.place == b.place;
}

// Twins, or members of one elite unit: they share a session.
bool LogInTogether(uint32 guidA, Bot const& a, uint32 guidB, Bot const& b)
{
    uint32 const unit = TofuElites::UnitOf(guidA);
    return AreTwins(a, b) || (unit && unit == TofuElites::UnitOf(guidB));
}

bool IsTopLeveler(Bot const& bot) { return bot.place.high == TOP_LEVEL && bot.place.low < TOP_LEVEL; }

// 0 while the guild does not exist; ganker guilds belong to mod-autonomous-altbots.
uint32 RoleGuildId(Role role)
{
    switch (role)
    {
        case Role::GANKER:
            return TofuAutonomousAlt::GetGankSettings().mapGankerGuildId;
        case Role::ASSASSIN:
            return TofuAutonomousAlt::GetGankSettings().assassinGuildId;
        case Role::ROLEPLAYER:
            return g_RoleplayerGuildId;
        case Role::ELITE:
            return g_EliteGuildId;
        default:
            return 0;
    }
}

bool LeadsGuild(uint32 guid, uint32 guildId)
{
    Guild const* guild = guildId ? sGuildMgr->GetGuildById(guildId) : nullptr;
    return guild && guild->GetLeaderGUID() == PlayerGuid(guid);
}

void LeaveGuild(uint32 guid, uint32 guildId)
{
    if (Guild* guild = sGuildMgr->GetGuildById(guildId))
    {
        guild->DeleteMember(PlayerGuid(guid));
        // The guild is gone when its last member left.
        if (Guild* left = sGuildMgr->GetGuildById(guildId))
            PlayerbotGuildMgr::instance().OnGuildUpdate(left);
    }
}

// Finds the guild by name, or creates it with an online bot of the role as leader (Guild::Create needs a session).
uint32 FindOrCreateGuild(std::string const& name, Role role)
{
    if (name.empty())
        return 0;

    if (Guild const* guild = sGuildMgr->GetGuildByName(name))
    {
        if (sPlayerbotAIConfig.IsInRandomAccountList(
                sCharacterCache->GetCharacterAccountIdByGuid(guild->GetLeaderGUID())))
            return guild->GetId();

        static std::set<std::string> reported;
        if (reported.insert(name).second)
            LOG_ERROR("server.loading", "TofuPopulation: the guild {} is led by a player character; its bots stay out.",
                      name);
        return 0;
    }

    for (auto const& [guid, bot] : g_Bots)
    {
        if (bot.place.role != role)
            continue;

        Player* leader = ObjectAccessor::FindPlayer(PlayerGuid(guid));
        if (!leader || !leader->GetSession() || !leader->GetSession()->IsHeadless() || leader->GetGroup() ||
            LeadsGuild(guid, leader->GetGuildId()))
            continue;

        if (uint32 const oldGuild = leader->GetGuildId())
            LeaveGuild(guid, oldGuild);
        if (!PlayerbotGuildMgr::instance().CreateGuild(leader, name))
            return 0;

        LOG_INFO("server.loading", "TofuPopulation: created the guild {} (ID {}) led by {}.", name,
                 leader->GetGuildId(), leader->GetName());
        return leader->GetGuildId();
    }
    return 0;
}

// Puts every bot of a role with a guild in it, and takes every other bot out of the role guilds.
void UpdateGuilds()
{
    uint32 const roleplayerGuild = FindOrCreateGuild(g_Settings.roleplayerGuild, Role::ROLEPLAYER);
    uint32 const eliteGuild = FindOrCreateGuild(g_Settings.eliteGuild, Role::ELITE);
    {
        std::unique_lock lock(g_Mutex);
        g_RoleplayerGuildId = roleplayerGuild;
        g_EliteGuildId = eliteGuild;
    }

    uint32 joined = 0;
    uint32 left = 0;
    for (auto const& [guid, bot] : g_Bots)
    {
        uint32 const current = sCharacterCache->GetCharacterGuildIdByGuid(PlayerGuid(guid));
        uint32 const wanted = RoleGuildId(bot.place.role);
        if (current == wanted)
            continue;

        Guild* guild = wanted ? sGuildMgr->GetGuildById(wanted) : nullptr;
        if (wanted && !guild)
            continue;

        if (current)
        {
            // An ordinary bot stays in its ordinary guild; one with a role leaves any other guild it does not lead.
            if (wanted ? LeadsGuild(guid, current) && !IsRoleGuild(current) : !IsRoleGuild(current))
                continue;
            LeaveGuild(guid, current);
            ++left;
        }

        if (guild && guild->AddMember(PlayerGuid(guid)))
        {
            PlayerbotGuildMgr::instance().OnGuildUpdate(guild);
            ++joined;
        }
    }

    for (uint32 guid : g_LeftOver)
    {
        uint32 const current = sCharacterCache->GetCharacterGuildIdByGuid(PlayerGuid(guid));
        if (!current || !IsRoleGuild(current))
            continue;
        LeaveGuild(guid, current);
        ++left;
    }

    if (joined || left)
        LOG_INFO("server.loading", "TofuPopulation: {} bot(s) joined their role guild, {} left another guild.", joined,
                 left);
}

void LogStatus(std::unordered_set<uint32> const& botSet)
{
    std::map<uint32, uint32> online;
    std::array<uint32, 2> teams{};
    for (uint32 guid : botSet)
        if (auto it = g_Bots.find(guid); it != g_Bots.end())
        {
            ++online[it->second.place.low];
            ++teams[it->second.team ? 1 : 0];
        }

    std::string brackets;
    for (auto const& [low, count] : online)
        brackets += Acore::StringFormat("{}{}+: {}", brackets.empty() ? "" : ", ", low, count);
    LOG_INFO("server.loading",
             "TofuPopulation: {} of {} bots online (target {}), {} Alliance and {} Horde; by bracket {}; {} logged out and "
             "{} restarted since the last line.",
             botSet.size(), g_Bots.size(), OnlineTarget(), teams[0], teams[1], brackets, g_Logouts, g_Restarts);
    g_Logouts = 0;
    g_Restarts = 0;
}
}  // namespace

void Load()
{
    static bool loaded = false;
    if (loaded)
        return;
    loaded = true;

    auto const number = [](char const* key, uint32 fallback)
    { return sConfigMgr->GetOption<uint32>(std::string("Playerbots.TofuPopulation.") + key, fallback); };
    auto const percent = [&number](char const* key, uint32 fallback)
    { return std::min<uint32>(100, number(key, fallback)); };

    Settings& settings = g_Settings;
    settings.enabled = sConfigMgr->GetOption<bool>("Playerbots.TofuPopulation.Enable", false);
    settings.shares.level80Pct = percent("Level80Pct", 20);
    settings.shares.bracketSize = std::clamp<uint32>(number("BracketSize", 5), 2, TOP_LEVEL);
    settings.shares.gankerPct = percent("GankerPct", 25);
    settings.shares.assassinPct = percent("AssassinPct", 25);
    settings.shares.roleplayerPct = percent("RoleplayerPct", 0);
    settings.shares.elitePct = percent("ElitePct", 90);
    settings.shares.perFaction = number("PerFaction", 0);
    settings.onlinePct = percent("OnlinePct", 50);
    settings.sessionMin = std::clamp<uint32>(number("SessionMinMinutes", 60), 1, 10080) * MINUTE;
    settings.sessionMax =
        std::max(settings.sessionMin, std::clamp<uint32>(number("SessionMaxMinutes", 240), 1, 10080) * MINUTE);
    settings.topStay = std::min<uint32>(number("TopStayMinutes", 120), 525600) * MINUTE;
    settings.roleplayerGuild = sConfigMgr->GetOption<std::string>("Playerbots.TofuPopulation.RoleplayerGuild",
                                                                  "Role Players of Azeroth");
    settings.eliteGuild = sConfigMgr->GetOption<std::string>("Playerbots.TofuPopulation.EliteGuild", "Method");

    LOG_INFO("server.loading", "TofuPopulation: {}.", settings.enabled ? "enabled" : "disabled");
}

bool Enabled() { return g_Settings.enabled; }

uint32 BracketTop(uint32 guid)
{
    if (!Enabled())
        return 0;
    std::shared_lock lock(g_Mutex);
    auto it = g_Bots.find(guid);
    return it != g_Bots.end() ? it->second.place.high : 0;
}

uint32 GearTier(uint32 guid)
{
    if (!Enabled())
        return 0;
    std::shared_lock lock(g_Mutex);
    auto it = g_Bots.find(guid);
    return it != g_Bots.end() ? it->second.gearTier : 0;
}

bool IsRoleGuild(uint32 guildId)
{
    if (!guildId)
        return false;
    if (TofuAutonomousAlt::IsGankGuild(guildId))
        return true;
    if (!Enabled())
        return false;
    std::shared_lock lock(g_Mutex);
    return guildId == g_RoleplayerGuildId || guildId == g_EliteGuildId;
}

bool HasRoleGuild(uint32 guid)
{
    if (!Enabled())
        return false;

    Role role;
    {
        std::shared_lock lock(g_Mutex);
        auto it = g_Bots.find(guid);
        if (it == g_Bots.end())
            return false;
        role = it->second.place.role;
    }
    switch (role)
    {
        case Role::ROLEPLAYER:
            return !g_Settings.roleplayerGuild.empty();
        case Role::ELITE:
            return !g_Settings.eliteGuild.empty();
        case Role::GANKER:
        case Role::ASSASSIN:
            return RoleGuildId(role) != 0;
        default:
            return false;
    }
}

bool IsRoleGuildName(std::string const& name)
{
    return Enabled() && !name.empty() && (name == g_Settings.roleplayerGuild || name == g_Settings.eliteGuild);
}

uint32 LimitXP(Player* bot, uint32 amount)
{
    uint32 const top = BracketTop(bot->GetGUID().GetCounter());
    if (!top || !amount)
        return amount;

    uint32 const level = bot->GetLevel();
    if (level >= top)
        return 0;

    uint64 room = sObjectMgr->GetXPForLevel(level);
    room -= std::min<uint64>(room, bot->GetUInt32Value(PLAYER_XP));
    for (uint32 next = level + 1; next < top && room < amount; ++next)
        room += sObjectMgr->GetXPForLevel(next);
    return static_cast<uint32>(std::min<uint64>(amount, room));
}

void Prepare(std::vector<uint32> const& accounts)
{
    if (!Enabled() || g_Prepared)
        return;
    g_Prepared = true;

    if (accounts.empty())
    {
        LOG_ERROR("server.loading", "TofuPopulation: there are no random-bot accounts.");
        return;
    }

    std::unordered_map<uint32, Bot> stored;
    if (QueryResult result = PlayerbotsDatabase.Query(
            "SELECT guid, role, bracket_low, bracket_high, gear_tier, run_start, top_played, slot, run "
            "FROM playerbots_tofu_population"))
    {
        do
        {
            Field* fields = result->Fetch();
            Bot bot;
            bot.place.role = static_cast<Role>(fields[1].Get<uint8>());
            bot.place.low = fields[2].Get<uint8>();
            bot.place.high = fields[3].Get<uint8>();
            bot.gearTier = fields[4].Get<uint8>();
            bot.runStart = fields[5].Get<uint32>();
            bot.topPlayed = fields[6].Get<uint32>();
            bot.topSaved = bot.topPlayed;
            bot.slot = fields[7].Get<uint16>();
            bot.run = fields[8].Get<uint32>();
            stored[fields[0].Get<uint32>()] = bot;
        } while (result->NextRow());
    }

    std::string accountList;
    for (uint32 account : accounts)
        accountList += (accountList.empty() ? "" : ",") + std::to_string(account);

    std::vector<Candidate> candidates;
    std::unordered_map<uint32, uint8> classes;
    std::unordered_map<uint32, Bot> bots;
    if (QueryResult result = CharacterDatabase.Query(
            "SELECT c.guid, c.race, c.class, c.level, c.logout_time, IFNULL(gm.guildid, 0) FROM characters c "
            "LEFT JOIN guild_member gm ON gm.guid = c.guid WHERE c.account IN ({}) AND c.deleteDate IS NULL "
            "ORDER BY c.guid",
            accountList))
    {
        do
        {
            Field* fields = result->Fetch();
            Candidate candidate;
            candidate.guid = fields[0].Get<uint32>();
            candidate.team = Player::TeamIdForRace(fields[1].Get<uint8>()) == TEAM_ALLIANCE ? 0 : 1;
            candidate.playerClass = fields[2].Get<uint8>();
            candidate.deathKnight = candidate.playerClass == CLASS_DEATH_KNIGHT;
            candidate.level = fields[3].Get<uint8>();
            if (candidate.deathKnight && sPlayerbotAIConfig.DisableDeathKnightLogin)
                continue;

            Bot bot;
            if (auto it = stored.find(candidate.guid); it != stored.end())
            {
                bot = it->second;
                candidate.hasPlace = true;
                candidate.place = bot.place;
                candidate.slot = bot.slot;
            }
            bot.team = candidate.team;
            bot.deathKnight = candidate.deathKnight;
            bot.level = candidate.level;
            bot.lastOnline = fields[4].Get<uint32>();

            uint32 const guildId = fields[5].Get<uint32>();
            candidate.leadsOrdinaryGuild = !TofuAutonomousAlt::IsGankGuild(guildId) && LeadsGuild(candidate.guid, guildId);
            if (Guild const* guild = sGuildMgr->GetGuildById(guildId); guild && IsRoleGuildName(guild->GetName()))
                candidate.leadsOrdinaryGuild = false;
            if (!candidate.hasPlace && TofuAutonomousAlt::IsGankGuild(guildId))
            {
                candidate.hasRoleHint = true;
                candidate.roleHint = guildId == RoleGuildId(Role::ASSASSIN) ? Role::ASSASSIN : Role::GANKER;
            }

            candidates.push_back(candidate);
            classes[candidate.guid] = candidate.playerClass;
            bots[candidate.guid] = bot;
        } while (result->NextRow());
    }

    if (candidates.empty())
    {
        LOG_ERROR("server.loading", "TofuPopulation: no random-bot characters found; the stored places are kept.");
        return;
    }

    // More characters than MaxRandomBots: those with a place and those in a ganker guild come first.
    if (candidates.size() > sPlayerbotAIConfig.MaxRandomBots)
    {
        std::stable_sort(candidates.begin(), candidates.end(), [](Candidate const& a, Candidate const& b)
                         { return a.hasPlace * 2 + a.hasRoleHint > b.hasPlace * 2 + b.hasRoleHint; });
        candidates.resize(sPlayerbotAIConfig.MaxRandomBots);
    }

    Assign(candidates, g_Settings.shares, Rng());

    std::unordered_map<uint32, Bot> assigned;
    std::array<uint32, ROLE_COUNT> roles{};
    std::map<std::pair<uint32, uint32>, uint32> brackets;
    uint32 changed = 0;
    uint32 outside = 0;
    std::map<std::tuple<Role, uint8, uint32>, uint32> twins;
    PlayerbotsDatabaseTransaction trans = PlayerbotsDatabase.BeginTransaction();
    for (Candidate const& candidate : candidates)
    {
        if (!candidate.assigned)
        {
            g_LeftOver.push_back(candidate.guid);
            continue;
        }

        Bot& bot = bots[candidate.guid];
        ++twins[{candidate.place.role, candidate.place.low, candidate.slot}];
        bool const isNew = !stored.contains(candidate.guid);
        bool const moved = isNew || !(bot.place == candidate.place);
        bool const newSlot = moved || bot.slot != candidate.slot;
        if (newSlot)
        {
            bot.slot = candidate.slot;
            bot.run = 0;
        }
        if (!moved && newSlot && bot.gearTier)
            trans->Append(RowSql(candidate.guid, bot));
        if (moved || !bot.gearTier)
        {
            // The tier its gear was made for, so a bot that stays at its level keeps matching gear.
            if (!bot.gearTier)
                bot.gearTier = TofuGearTiers::TierFromGuid(candidate.guid);
            if (isNew)
                bot.runStart = Now();
            bot.place = candidate.place;
            bot.topPlayed = 0;
            bot.topSaved = 0;
            trans->Append(RowSql(candidate.guid, bot));
            ++changed;
        }
        ++roles[static_cast<std::size_t>(bot.place.role)];
        ++brackets[{bot.place.low, bot.place.high}];
        if (bot.level < bot.place.low || bot.level > bot.place.high)
            ++outside;
        assigned[candidate.guid] = bot;
    }
    for (auto const& [guid, bot] : stored)
        if (!assigned.contains(guid))
            trans->Append(Acore::StringFormat("DELETE FROM playerbots_tofu_population WHERE guid = {}", guid));
    PlayerbotsDatabase.CommitTransaction(trans);

    {
        std::unique_lock lock(g_Mutex);
        g_Bots = std::move(assigned);
    }

    std::vector<TofuElites::Member> elites;
    for (auto const& [guid, bot] : g_Bots)
        if (bot.place.role == Role::ELITE)
        {
            TofuElites::Member member;
            member.guid = guid;
            member.team = bot.team;
            member.playerClass = classes[guid];
            elites.push_back(member);
        }
    TofuElites::Prepare(std::move(elites), !HasTwins());

    std::string roleText;
    for (uint32 i = 0; i < ROLE_COUNT; ++i)
        roleText += Acore::StringFormat("{}{} {}", i ? ", " : "", ROLE_NAMES[i], roles[i]);
    std::string bracketText;
    for (auto const& [range, count] : brackets)
        bracketText += range.first == range.second
                           ? Acore::StringFormat("{}{}: {}", bracketText.empty() ? "" : ", ", range.first, count)
                           : Acore::StringFormat("{}{}-{}: {}", bracketText.empty() ? "" : ", ", range.first,
                                                 range.second, count);
    LOG_INFO("server.loading", "TofuPopulation: {} bots, {} online at a time; {}.", g_Bots.size(), OnlineTarget(),
             roleText);
    LOG_INFO("server.loading",
             "TofuPopulation: brackets {}; {} place(s) new or changed; {} bot(s) outside their bracket restart at their "
             "next login.",
             bracketText, changed, outside);
    if (HasTwins())
    {
        auto const alone = std::count_if(twins.begin(), twins.end(), [](auto const& twin) { return twin.second < 2; });
        LOG_INFO("server.loading",
                 "TofuPopulation: {} pair(s) of Alliance and Horde twins, {} bot(s) without a twin, {} character(s) left "
                 "over.",
                 twins.size() - alone, alone, g_LeftOver.size());
    }
}

uint32 OnlineTarget()
{
    uint32 const target = static_cast<uint32>((g_Bots.size() * g_Settings.onlinePct + 50) / 100);
    return HasTwins() ? target - target % 2 : target;
}

std::vector<uint32> Update(std::unordered_set<uint32> const& botSet)
{
    static uint32 lastUpdate = 0;
    static uint32 lastGuilds = 0;
    static uint32 lastStatus = 0;

    uint32 const now = Now();
    uint32 const elapsed = lastUpdate ? std::min(now - lastUpdate, MAX_TICK_SECONDS) : 0;
    lastUpdate = now;

    std::vector<uint32> over;
    uint32 online = 0;
    for (uint32 guid : botSet)
    {
        auto it = g_Bots.find(guid);
        if (it == g_Bots.end())
        {
            over.push_back(guid);
            continue;
        }

        // These fields are the world thread's own, so no lock.
        Bot& bot = it->second;
        Player* player = ObjectAccessor::FindConnectedPlayer(PlayerGuid(guid));
        if (!player)
        {
            bot.checkRestart = true;
            continue;
        }

        ++online;
        bot.level = player->GetLevel();
        bot.lastOnline = now;
        if (IsTopLeveler(bot) && bot.level >= TOP_LEVEL)
        {
            bot.topPlayed += elapsed;
            if (bot.topPlayed >= bot.topSaved + TOP_SAVE_SECONDS)
                Save(guid, bot);
        }

        bot.sessionLeft -= std::min(bot.sessionLeft, elapsed);
        if (!bot.sessionLeft)
            over.push_back(guid);
    }

    if (online && now >= lastGuilds + GUILD_CHECK_SECONDS)
    {
        lastGuilds = now;
        UpdateGuilds();
    }
    if (online && now >= lastStatus + STATUS_LOG_SECONDS)
    {
        if (lastStatus)
            LogStatus(botSet);
        lastStatus = now;
    }
    return over;
}

std::vector<uint32> Pick(std::unordered_set<uint32> const& botSet, uint32 count, bool filled)
{
    if (!count)
        return {};

    std::vector<RosterEntry> roster;
    roster.reserve(g_Bots.size());
    for (auto const& [guid, bot] : g_Bots)
        roster.push_back(
            {guid, bot.team, bot.place, bot.slot, TofuElites::UnitOf(guid), botSet.contains(guid), bot.lastOnline});

    std::vector<uint32> const picks = PickNext(std::move(roster), g_Settings.onlinePct, count, HasTwins(), Rng());
    Bot const* previous = nullptr;
    uint32 previousGuid = 0;
    for (uint32 guid : picks)
    {
        Bot& bot = g_Bots[guid];
        // Spread over the whole range while the set fills, so the first sessions do not end together.
        bot.sessionLeft = previous && LogInTogether(previousGuid, *previous, guid, bot)
                              ? previous->sessionLeft
                              : urand(filled ? g_Settings.sessionMin : MINUTE, g_Settings.sessionMax);
        bot.checkRestart = true;
        previous = &bot;
        previousGuid = guid;
    }
    return picks;
}

void EndSession(uint32 guid)
{
    auto it = g_Bots.find(guid);
    if (it == g_Bots.end())
        return;

    it->second.sessionLeft = 0;
    for (auto& [otherGuid, other] : g_Bots)
        if (LogInTogether(guid, it->second, otherGuid, other))
            other.sessionLeft = 0;
}

bool ChecksRestart(uint32 guid)
{
    auto it = g_Bots.find(guid);
    return it != g_Bots.end() && it->second.checkRestart;
}

bool HasRole(uint32 guid, Role role)
{
    auto it = g_Bots.find(guid);
    return it != g_Bots.end() && it->second.place.role == role;
}

void OnSessionEnd(uint32 guid)
{
    auto it = g_Bots.find(guid);
    if (it == g_Bots.end())
        return;

    Bot& bot = it->second;
    bot.sessionLeft = 0;
    bot.lastOnline = Now();
    bot.checkRestart = true;
    if (bot.topPlayed != bot.topSaved)
        Save(guid, bot);
    ++g_Logouts;
}

uint32 TakeRestart(Player* player)
{
    uint32 const guid = player->GetGUID().GetCounter();
    auto it = g_Bots.find(guid);
    if (it == g_Bots.end() || !it->second.checkRestart)
        return 0;

    Bot& bot = it->second;
    bot.checkRestart = false;
    bot.level = player->GetLevel();

    LevelCounts counts{};
    for (auto const& [otherGuid, other] : g_Bots)
        if (other.place.low == bot.place.low && other.place.high == bot.place.high &&
            (!HasTwins() || other.team == bot.team))
            ++counts[std::min<uint32>(other.level, TOP_LEVEL)];

    uint32 level = RestartLevel(bot.level, bot.place, bot.deathKnight, counts, bot.topPlayed, g_Settings.topStay);
    // The level 80 share never leaves its level, so it starts over once to get its twin's gear tier.
    if (!level && HasTwins() && !bot.run && bot.place.low == bot.place.high)
        level = bot.place.high;
    // An elite whose unit was just formed starts over once, in the spec of its job.
    if (!level && TofuElites::NeedsNewSpec(guid))
        level = bot.place.high;
    if (!level)
        return 0;
    TofuElites::GotNewSpec(guid);

    ++bot.run;
    uint32 const tier = RollGearTier(bot);
    {
        std::unique_lock lock(g_Mutex);
        bot.gearTier = tier;
    }
    bot.level = static_cast<uint8>(level);
    bot.runStart = Now();
    bot.topPlayed = 0;
    Save(guid, bot);
    ++g_Restarts;
    LOG_INFO("playerbots", "TofuPopulation: {} (level {}) restarted at level {} (bracket {}-{}, {}, gear tier {})",
             player->GetName(), player->GetLevel(), level, bot.place.low, bot.place.high,
             ROLE_NAMES[static_cast<std::size_t>(bot.place.role)], tier);
    return level;
}
}  // namespace TofuPopulation
