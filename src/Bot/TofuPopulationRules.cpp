/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuPopulationRules.h"

#include <algorithm>
#include <map>
#include <tuple>

namespace TofuPopulation
{
namespace
{
struct Cell
{
    Place place;
    uint32 quota = 0;
    uint32 used = 0;

    bool Open() const { return used < quota; }
    double Room() const { return quota ? double(quota - used) / quota : 0.0; }
};

uint32 Percent(uint32 total, uint32 pct) { return (total * std::min<uint32>(pct, 100) + 50) / 100; }

uint32 Distance(uint8 level, Place const& place)
{
    if (level < place.low)
        return place.low - level;
    return level > place.high ? level - place.high : 0;
}

// A level 80 bot belongs to the level 80 share before the top leveling bracket.
bool IsHome(Candidate const& bot, Place const& place)
{
    if (Distance(bot.level, place))
        return false;
    return bot.level < TOP_LEVEL || place.low == TOP_LEVEL || bot.hasRoleHint;
}

class TeamPlan
{
public:
    TeamPlan(Shares const& shares, uint32 count, std::size_t& cursor) : lows(BracketLows(shares.bracketSize))
    {
        uint32 const top = Percent(count, shares.level80Pct);
        uint32 const elites = Percent(top, shares.elitePct);
        uint32 const levelers = count - top;
        uint32 const allGankers = Percent(levelers, shares.gankerPct);
        uint32 const assassins = Percent(allGankers, shares.assassinPct);
        uint32 const roleplayers = std::min(levelers - allGankers, Percent(levelers, shares.roleplayerPct));

        AddLevelers(Role::NORMAL, levelers - allGankers - roleplayers, cursor);
        AddLevelers(Role::GANKER, allGankers - assassins, cursor);
        AddLevelers(Role::ASSASSIN, assassins, cursor);
        AddLevelers(Role::ROLEPLAYER, roleplayers, cursor);
        cells.push_back({{Role::ELITE, TOP_LEVEL, TOP_LEVEL}, elites, 0});
        cells.push_back({{Role::ADVENTURER, TOP_LEVEL, TOP_LEVEL}, top - elites, 0});
    }

    bool Allowed(Candidate const& bot, Place const& place) const
    {
        if (bot.leadsOrdinaryGuild && place.role != Role::NORMAL && place.role != Role::ADVENTURER)
            return false;
        // The last bracket always takes death knights, whatever the bracket size.
        return !bot.deathKnight || place.low >= DEATH_KNIGHT_MIN_LEVEL || place.low == lows.back();
    }

    bool Keep(Candidate& bot)
    {
        for (Cell& cell : cells)
            if (cell.place == bot.place && cell.Open() && Allowed(bot, cell.place))
                return Take(bot, cell);
        return false;
    }

    // Home: only a place that holds the bot's level. Otherwise the open place nearest to it. `role` limits both.
    bool Put(Candidate& bot, bool home, Role const* role)
    {
        Cell* best = nullptr;
        for (Cell& cell : cells)
        {
            if (!cell.Open() || !Allowed(bot, cell.place) || (role && cell.place.role != *role))
                continue;
            if (home && !IsHome(bot, cell.place))
                continue;
            if (!best || std::make_pair(Distance(bot.level, cell.place), -cell.Room()) <
                             std::make_pair(Distance(bot.level, best->place), -best->Room()))
                best = &cell;
        }
        return best && Take(bot, *best);
    }

    // The open place with the highest levels.
    bool PutHighest(Candidate& bot)
    {
        Cell* best = nullptr;
        for (Cell& cell : cells)
        {
            if (!cell.Open() || !Allowed(bot, cell.place))
                continue;
            if (!best || std::make_pair(cell.place.low, cell.Room()) > std::make_pair(best->place.low, best->Room()))
                best = &cell;
        }
        return best && Take(bot, *best);
    }

private:
    std::vector<uint8> lows;
    std::vector<Cell> cells;

    bool Take(Candidate& bot, Cell& cell)
    {
        ++cell.used;
        bot.place = cell.place;
        bot.assigned = true;
        return true;
    }

    // Even over the brackets; the bots left over go to the next brackets in turn (`cursor` runs on over the roles and
    // teams), so the bracket totals stay even too.
    void AddLevelers(Role role, uint32 count, std::size_t& cursor)
    {
        std::size_t const brackets = lows.size();
        std::size_t const first = cells.size();
        for (std::size_t i = 0; i < brackets; ++i)
        {
            uint8 const high = i + 1 < brackets ? lows[i + 1] - 1 : TOP_LEVEL;
            cells.push_back({{role, lows[i], high}, uint32(count / brackets), 0});
        }
        for (uint32 left = count % brackets; left; --left)
            ++cells[first + cursor++ % brackets].quota;
    }
};
}  // namespace

std::vector<uint8> BracketLows(uint32 bracketSize)
{
    uint32 const size = std::clamp<uint32>(bracketSize, 2, TOP_LEVEL);
    std::vector<uint8> lows;
    for (uint32 low = 1; low + size - 1 <= TOP_LEVEL; low += size)
        lows.push_back(static_cast<uint8>(low));
    return lows;
}

void Assign(std::vector<Candidate>& candidates, Shares const& shares, std::mt19937& rng)
{
    std::size_t cursor = 0;
    for (uint8 team = 0; team < 2; ++team)
    {
        std::vector<Candidate*> open;
        for (Candidate& bot : candidates)
            if (bot.team == team)
                open.push_back(&bot);

        TeamPlan plan(shares, static_cast<uint32>(open.size()), cursor);

        // Runs `put` on every bot still without a place that passes `wanted`.
        auto const pass = [&open](auto&& wanted, auto&& put)
        {
            std::erase_if(open, [&](Candidate* bot) { return wanted(*bot) && put(*bot); });
        };
        auto const all = [](Candidate const&) { return true; };

        std::sort(open.begin(), open.end(), [](Candidate* a, Candidate* b) { return a->guid < b->guid; });
        pass([](Candidate const& bot) { return bot.hasPlace; }, [&](Candidate& bot) { return plan.Keep(bot); });

        // A stored place that no longer fits still tells the role.
        for (Candidate* bot : open)
            if (bot->hasPlace)
            {
                bot->hasRoleHint = true;
                bot->roleHint = bot->place.role;
            }

        // The bots with the fewest possible places go first, here and below.
        std::shuffle(open.begin(), open.end(), rng);
        for (bool home : {true, false})
            pass([](Candidate const& bot) { return bot.hasRoleHint && bot.deathKnight; },
                 [&](Candidate& bot) { return plan.Put(bot, home, &bot.roleHint); });
        for (bool home : {true, false})
            pass([](Candidate const& bot) { return bot.hasRoleHint; },
                 [&](Candidate& bot) { return plan.Put(bot, home, &bot.roleHint); });
        for (Candidate* bot : open)
            bot->hasRoleHint = false;

        for (bool home : {true, false})
            pass([](Candidate const& bot) { return bot.leadsOrdinaryGuild; },
                 [&](Candidate& bot) { return plan.Put(bot, home, nullptr); });
        for (bool home : {true, false})
            pass([](Candidate const& bot) { return bot.deathKnight; },
                 [&](Candidate& bot) { return plan.Put(bot, home, nullptr); });

        pass(all, [&](Candidate& bot) { return plan.Put(bot, true, nullptr); });

        // The rest changes bracket: the highest levels take the highest places.
        std::stable_sort(open.begin(), open.end(), [](Candidate* a, Candidate* b) { return a->level > b->level; });
        pass(all, [&](Candidate& bot) { return plan.PutHighest(bot); });
    }
}

uint32 RestartLevel(uint32 level, Place const& place, bool deathKnight, LevelCounts const& counts, uint32 topPlayed,
                    uint32 topStay)
{
    if (place.low == place.high)
        return level == place.high ? 0 : place.high;

    uint32 const low = deathKnight ? std::max<uint32>(place.low, DEATH_KNIGHT_MIN_LEVEL) : place.low;
    auto const emptiest = [&](uint32 last)
    {
        uint32 best = low;
        for (uint32 i = low + 1; i <= last; ++i)
            if (counts[i] < counts[best])
                best = i;
        return best;
    };

    if (level < low || level > place.high)
        return emptiest(place.high - 1);

    if (level == place.high)
    {
        if (place.high == TOP_LEVEL)
            return topPlayed >= topStay ? low : 0;
        return emptiest(place.high - 1);
    }

    if (level == low)
        return 0;

    uint32 total = 0;
    for (uint32 i = low; i <= place.high; ++i)
        total += counts[i];
    uint32 const levels = place.high - low + 1;
    if (counts[level] <= (total + levels - 1) / levels)
        return 0;

    uint32 const lower = emptiest(level - 1);
    return counts[lower] + 1 < counts[level] ? lower : 0;
}

std::vector<uint32> PickNext(std::vector<RosterEntry> roster, uint32 onlinePct, uint32 count, std::mt19937& rng)
{
    struct Group
    {
        int64 members = 0;
        int64 inSet = 0;
        std::vector<RosterEntry const*> waiting;  // the next one last
    };

    std::shuffle(roster.begin(), roster.end(), rng);
    std::map<std::tuple<Role, uint8, uint8>, Group> groups;
    for (RosterEntry const& entry : roster)
    {
        Group& group = groups[{entry.place.role, entry.place.low, entry.team}];
        ++group.members;
        if (entry.inSet)
            ++group.inSet;
        else
            group.waiting.push_back(&entry);
    }
    for (auto& [key, group] : groups)
        std::stable_sort(group.waiting.begin(), group.waiting.end(),
                         [](RosterEntry const* a, RosterEntry const* b) { return a->lastOnline > b->lastOnline; });

    std::vector<uint32> picks;
    while (picks.size() < count)
    {
        Group* best = nullptr;
        int64 bestShort = 0;
        for (auto& [key, group] : groups)
        {
            if (group.waiting.empty())
                continue;
            int64 const missing = group.members * onlinePct - group.inSet * 100;
            if (!best || missing > bestShort ||
                (missing == bestShort && group.waiting.back()->lastOnline < best->waiting.back()->lastOnline))
            {
                best = &group;
                bestShort = missing;
            }
        }
        if (!best)
            break;

        picks.push_back(best->waiting.back()->guid);
        best->waiting.pop_back();
        ++best->inSet;
    }
    return picks;
}
}  // namespace TofuPopulation
