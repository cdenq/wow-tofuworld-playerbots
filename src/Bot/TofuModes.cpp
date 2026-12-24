/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuModes.h"

#include "Config.h"
#include "GameTime.h"
#include "Log.h"
#include "Player.h"
#include "Random.h"
#include "StringConvert.h"
#include "Tokenize.h"
#include "TofuAutonomousAlt.h"
#include "TofuPopulation.h"

#include <algorithm>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

namespace TofuModes
{
namespace
{
using TofuPopulation::Role;

constexpr uint32 MAX_TICK_SECONDS = 120;  // a longer gap between two updates is not play time
constexpr uint32 STATUS_LOG_SECONDS = 30 * MINUTE;
constexpr uint32 CITY_MIN_LEVEL = 10;  // playerbots sends no lower bot to a city
constexpr uint32 MAX_ENTER_TRIES = 10;
constexpr uint32 HUNT_RETRY_SECONDS = 10 * MINUTE;  // after a hunt that could not begin
constexpr double HUNT_MEAN_START = 10.0;  // minutes, until hunts have ended
constexpr double HUNT_MEAN_WEIGHT = 0.05;
constexpr uint32 MODE_ROLES = 5;  // every role but the adventurers
constexpr char const* ROLE_NAMES[MODE_ROLES] = {"normal", "ganker", "assassin", "roleplayer", "elite"};
constexpr char const* MODE_NAMES[MODE_COUNT] = {"none", "World", "City", "Hunting"};

struct Settings
{
    bool enabled = false;
    std::array<Shares, MODE_ROLES> shares{};
    uint32 worldMin = 30;  // minutes
    uint32 worldMax = 120;
    uint32 cityMin = 15;
    uint32 cityMax = 60;
    uint32 huntMax = 60;
};

struct Bot
{
    uint32 role = 0;
    Mode mode = Mode::NONE;
    Mode next = Mode::NONE;  // picked, not entered yet
    uint32 enterTries = 0;
    uint32 left = 0;    // seconds of the stay
    uint32 stayed = 0;  // seconds
    uint32 lastUpdate = 0;
    bool huntOver = false;
    bool hunted = false;      // a hunt began in this stay
    uint32 noHuntUntil = 0;  // unix time
};

Settings g_Settings;  // written once, before any bot exists

// Written on the world thread under the lock; the world thread reads without it.
std::shared_mutex g_Mutex;
std::unordered_map<uint32, Bot> g_Bots;

std::array<double, MODE_ROLES> g_HuntMean;                          // minutes
std::array<std::array<uint64, MODE_COUNT>, MODE_ROLES> g_Seconds{};  // since the last status line

uint32 Now() { return static_cast<uint32>(GameTime::GetGameTime().count()); }

std::mt19937& Rng()
{
    static std::mt19937 rng(std::random_device{}());
    return rng;
}

uint32 IndexOf(Role role) { return static_cast<uint32>(role); }

Shares ReadShares(char const* key, char const* fallback)
{
    auto const parse = [](std::string const& text, Shares& shares)
    {
        std::vector<std::string_view> const tokens = Acore::Tokenize(text, ',', true);
        if (tokens.size() != MODE_COUNT - 1)
            return false;
        uint32 sum = 0;
        for (std::size_t i = 0; i < tokens.size(); ++i)
        {
            std::size_t const first = tokens[i].find_first_not_of(' ');
            std::size_t const last = tokens[i].find_last_not_of(' ');
            if (first == std::string_view::npos)
                return false;
            Optional<uint32> const value = Acore::StringTo<uint32>(tokens[i].substr(first, last - first + 1));
            if (!value)
                return false;
            shares[i + 1] = *value;
            sum += *value;
        }
        return sum > 0;
    };

    Shares shares{};
    std::string const name = std::string("Playerbots.TofuModes.") + key;
    if (!parse(sConfigMgr->GetOption<std::string>(name, fallback), shares))
    {
        LOG_ERROR("server.loading", "TofuModes: {} needs 3 numbers (World, City, Hunting), not all 0; using {}.", name,
                  fallback);
        shares = Shares{};
        parse(fallback, shares);
    }
    return shares;
}

uint32 RollStay(Mode mode)
{
    switch (mode)
    {
        case Mode::CITY:
            return urand(g_Settings.cityMin * MINUTE, g_Settings.cityMax * MINUTE);
        case Mode::HUNTING:
            return g_Settings.huntMax * MINUTE;
        default:
            return urand(g_Settings.worldMin * MINUTE, g_Settings.worldMax * MINUTE);
    }
}

Mode PickNext(Player* bot, Bot const& self)
{
    MeanStays const means = {0.0, (g_Settings.worldMin + g_Settings.worldMax) / 2.0,
                             (g_Settings.cityMin + g_Settings.cityMax) / 2.0, g_HuntMean[self.role]};
    Shares const& shares = g_Settings.shares[self.role];
    bool const mayHunt = shares[static_cast<uint32>(Mode::HUNTING)] && Now() >= self.noHuntUntil &&
                         TofuAutonomousAlt::HasGankVictim(bot);
    return NextMode(shares, means, bot->GetLevel() >= CITY_MIN_LEVEL, mayHunt, Rng());
}
}  // namespace

void Load()
{
    static bool loaded = false;
    if (loaded)
        return;
    loaded = true;

    auto const minutes = [](char const* key, uint32 fallback)
    { return std::clamp<uint32>(sConfigMgr->GetOption<uint32>(std::string("Playerbots.TofuModes.") + key, fallback), 1, 1440); };

    Settings& settings = g_Settings;
    settings.enabled = sConfigMgr->GetOption<bool>("Playerbots.TofuModes.Enable", false);
    if (settings.enabled && !TofuPopulation::Enabled())
    {
        LOG_ERROR("server.loading", "TofuModes: needs Playerbots.TofuPopulation.Enable = 1; it stays off.");
        settings.enabled = false;
    }

    settings.shares[IndexOf(Role::NORMAL)] = ReadShares("NormalShares", "75,25,0");
    settings.shares[IndexOf(Role::GANKER)] = ReadShares("GankerShares", "20,25,55");
    settings.shares[IndexOf(Role::ASSASSIN)] = ReadShares("AssassinShares", "60,32,8");
    settings.shares[IndexOf(Role::ROLEPLAYER)] = ReadShares("RoleplayerShares", "25,65,0");
    settings.shares[IndexOf(Role::ELITE)] = ReadShares("EliteShares", "31,61,0");
    settings.worldMin = minutes("WorldMinMinutes", 30);
    settings.worldMax = std::max(settings.worldMin, minutes("WorldMaxMinutes", 120));
    settings.cityMin = minutes("CityMinMinutes", 15);
    settings.cityMax = std::max(settings.cityMin, minutes("CityMaxMinutes", 60));
    settings.huntMax = minutes("HuntingMaxMinutes", 60);
    g_HuntMean.fill(HUNT_MEAN_START);

    LOG_INFO("server.loading", "TofuModes: {}.", settings.enabled ? "enabled" : "disabled");
}

bool Enabled() { return g_Settings.enabled; }

bool Governs(Player* bot)
{
    if (!g_Settings.enabled || !bot)
        return false;

    std::shared_lock lock(g_Mutex);
    return g_Bots.contains(bot->GetGUID().GetCounter());
}

bool IsInCity(Player* bot)
{
    if (!g_Settings.enabled || !bot)
        return false;

    std::shared_lock lock(g_Mutex);
    auto const it = g_Bots.find(bot->GetGUID().GetCounter());
    return it != g_Bots.end() && it->second.mode == Mode::CITY;
}

bool MayHunt(uint32 guid)
{
    std::shared_lock lock(g_Mutex);
    auto const it = g_Bots.find(guid);
    return it != g_Bots.end() && it->second.mode == Mode::HUNTING && !it->second.huntOver;
}

void OnLogin(uint32 guid)
{
    if (!g_Settings.enabled || !TofuPopulation::BracketTop(guid))
        return;

    for (Role role : {Role::NORMAL, Role::GANKER, Role::ASSASSIN, Role::ROLEPLAYER, Role::ELITE})
        if (TofuPopulation::HasRole(guid, role))
        {
            Bot self;
            self.role = IndexOf(role);
            std::unique_lock lock(g_Mutex);
            g_Bots[guid] = self;
            return;
        }
}

void OnHuntStarted(uint32 guid)
{
    std::unique_lock lock(g_Mutex);
    if (auto const it = g_Bots.find(guid); it != g_Bots.end())
        it->second.hunted = true;
}

void OnHuntEnded(uint32 guid)
{
    std::unique_lock lock(g_Mutex);
    auto const it = g_Bots.find(guid);
    if (it == g_Bots.end() || it->second.mode != Mode::HUNTING)
        return;

    it->second.huntOver = true;
    if (!it->second.hunted)
        it->second.noHuntUntil = Now() + HUNT_RETRY_SECONDS;
}

void SendToWorld(uint32 guid)
{
    std::unique_lock lock(g_Mutex);
    auto const it = g_Bots.find(guid);
    if (it == g_Bots.end() || it->second.mode == Mode::WORLD)
        return;

    Bot& self = it->second;
    self.mode = Mode::WORLD;
    self.next = Mode::NONE;
    self.enterTries = 0;
    self.stayed = 0;
    self.left = RollStay(Mode::WORLD);
    self.huntOver = false;
    self.hunted = false;
}

Mode Update(Player* bot, bool ready)
{
    auto const it = g_Bots.find(bot->GetGUID().GetCounter());
    if (it == g_Bots.end())
        return Mode::NONE;

    Bot& self = it->second;
    uint32 const now = Now();
    uint32 const elapsed = self.lastUpdate ? std::min(now - self.lastUpdate, MAX_TICK_SECONDS) : 0;

    // Only the mode, `next`, and `huntOver` are read or written elsewhere.
    self.lastUpdate = now;
    self.stayed += elapsed;
    self.left -= std::min(self.left, elapsed);
    g_Seconds[self.role][static_cast<uint32>(self.mode)] += elapsed;

    if (self.left && !self.huntOver)
        return Mode::NONE;

    // The hunt stops as soon as its time is over, also when the bot cannot be moved yet.
    if (self.mode == Mode::HUNTING && !self.huntOver)
        OnHuntEnded(bot->GetGUID().GetCounter());

    if (!ready)
        return Mode::NONE;

    if (self.next == Mode::NONE || self.enterTries >= MAX_ENTER_TRIES)
    {
        self.next = PickNext(bot, self);
        self.enterTries = 0;
    }
    ++self.enterTries;
    return self.next;
}

void Entered(uint32 guid, Mode mode)
{
    std::unique_lock lock(g_Mutex);
    auto const it = g_Bots.find(guid);
    if (it == g_Bots.end())
        return;

    Bot& self = it->second;
    // Only real hunts count for the mean, or hunts that cannot begin would make hunting ever more likely.
    if (self.mode == Mode::HUNTING && self.hunted)
    {
        double& mean = g_HuntMean[self.role];
        mean += (std::max(self.stayed / double(MINUTE), 1.0) - mean) * HUNT_MEAN_WEIGHT;
    }
    self.mode = mode;
    self.next = Mode::NONE;
    self.enterTries = 0;
    self.stayed = 0;
    self.left = RollStay(mode);
    self.huntOver = false;
    self.hunted = false;
}

Mode Current(uint32 guid)
{
    auto const it = g_Bots.find(guid);
    return it != g_Bots.end() ? it->second.mode : Mode::NONE;
}

void LogStatus()
{
    static uint32 last = 0;
    if (!g_Settings.enabled)
        return;

    uint32 const now = Now();
    if (!last)
        last = now;
    if (now < last + STATUS_LOG_SECONDS)
        return;
    last = now;

    std::string text;
    for (uint32 role = 0; role < MODE_ROLES; ++role)
    {
        uint64 sum = 0;
        for (uint32 mode = 1; mode < MODE_COUNT; ++mode)
            sum += g_Seconds[role][mode];
        if (!sum)
            continue;
        text += Acore::StringFormat("{}{} {}/{}/{}", text.empty() ? "" : ", ", ROLE_NAMES[role],
                                    (g_Seconds[role][1] * 100 + sum / 2) / sum, (g_Seconds[role][2] * 100 + sum / 2) / sum,
                                    (g_Seconds[role][3] * 100 + sum / 2) / sum);
    }
    if (!text.empty())
        LOG_INFO("server.loading", "TofuModes: percent of time in World/City/Hunting since the last line: {}.", text);
    g_Seconds = {};
}

std::string Describe(uint32 guid)
{
    auto const it = g_Bots.find(guid);
    if (!g_Settings.enabled || it == g_Bots.end())
        return "";
    return Acore::StringFormat("{}, {} minute(s) left", MODE_NAMES[static_cast<uint32>(it->second.mode)],
                               (it->second.left + MINUTE - 1) / MINUTE);
}
}  // namespace TofuModes
