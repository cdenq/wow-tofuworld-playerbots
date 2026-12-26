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

// Gives both factions the same number of elites of each class: an elite of a class its faction has too many of trades places with an adventurer of a class it has too few of.
void MatchEliteClasses(std::vector<Candidate>& candidates)
{
    auto const find = [&candidates](uint8 team, Role role, uint8 playerClass) -> Candidate*
    {
        for (Candidate& bot : candidates)
            if (bot.assigned && bot.team == team && bot.place.role == role && bot.playerClass == playerClass &&
                (role == Role::ELITE || !bot.leadsOrdinaryGuild))
                return &bot;
        return nullptr;
    };

    std::map<uint8, int32> extra;  // elites of the class: team 0 minus team 1
    for (Candidate const& bot : candidates)
        if (bot.assigned && bot.place.role == Role::ELITE)
            extra[bot.playerClass] += bot.team ? -1 : 1;

    uint8 firstTeam = 0;  // takes turns, so both factions keep about as many of their elites
    for (auto& [many, more] : extra)
        for (auto& [few, less] : extra)
            while (more > 0 && less < 0)
            {
                bool traded = false;
                for (uint8 i = 0; i < 2 && !traded; ++i)
                {
                    uint8 const team = (firstTeam + i) % 2;
                    Candidate* elite = find(team, Role::ELITE, team ? few : many);
                    Candidate* adventurer = find(team, Role::ADVENTURER, team ? many : few);
                    if (!elite || !adventurer)
                        continue;
                    std::swap(elite->place, adventurer->place);
                    firstTeam = 1 - team;
                    traded = true;
                }
                if (!traded)
                    break;
                --more;
                ++less;
            }
}

// Numbers the bots of every role and bracket. A bot that kept its place keeps its slot; an elite only while its twin has its class.
void AssignSlots(std::vector<Candidate>& candidates, std::vector<Place> const& before)
{
    struct Members
    {
        std::vector<Candidate*> team[2];
    };
    std::map<std::pair<Role, uint8>, Members> cells;
    for (std::size_t i = 0; i < candidates.size(); ++i)
    {
        Candidate& bot = candidates[i];
        if (!bot.assigned || !bot.hasPlace || !(bot.place == before[i]))
            bot.slot = NO_SLOT;
        if (bot.assigned)
            cells[{bot.place.role, bot.place.low}].team[bot.team ? 1 : 0].push_back(&bot);
    }

    for (auto& [key, members] : cells)
    {
        std::size_t const size = std::max(members.team[0].size(), members.team[1].size());
        std::vector<Candidate*> taken[2] = {std::vector<Candidate*>(size), std::vector<Candidate*>(size)};
        for (uint8 team = 0; team < 2; ++team)
        {
            std::vector<Candidate*>& bots = members.team[team];
            std::sort(bots.begin(), bots.end(), [](Candidate* a, Candidate* b) { return a->guid < b->guid; });
            auto const sameClass = [&](Candidate const& bot, std::size_t slot)
            { return team && taken[0][slot] && taken[0][slot]->playerClass == bot.playerClass; };
            auto const give = [&](Candidate& bot, std::size_t slot)
            {
                bot.slot = static_cast<uint32>(slot);
                taken[team][slot] = &bot;
            };

            for (Candidate* bot : bots)
            {
                uint32 const slot = bot->slot;
                bot->slot = NO_SLOT;
                if (slot < size && !taken[team][slot] && (!team || key.first != Role::ELITE || sameClass(*bot, slot)))
                    give(*bot, slot);
            }
            for (bool match : {true, false})
                for (Candidate* bot : bots)
                    for (std::size_t slot = 0; slot < size && bot->slot == NO_SLOT; ++slot)
                        if (!taken[team][slot] && (!match || sameClass(*bot, slot)))
                            give(*bot, slot);
        }
    }
}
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
    bool const twins = shares.perFaction > 0;
    std::vector<Place> before;
    std::size_t sizes[2] = {0, 0};
    for (Candidate const& bot : candidates)
    {
        before.push_back(bot.place);
        ++sizes[bot.team ? 1 : 0];
    }
    std::size_t const places = std::min<std::size_t>(shares.perFaction, std::min(sizes[0], sizes[1]));

    std::size_t cursor = 0;
    for (uint8 team = 0; team < 2; ++team)
    {
        if (twins)
            cursor = 0;  // the bots left over go to the same brackets in both teams
        std::vector<Candidate*> open;
        for (Candidate& bot : candidates)
            if (bot.team == team)
                open.push_back(&bot);

        TeamPlan plan(shares, static_cast<uint32>(twins ? places : open.size()), cursor);

        // Runs `put` on every bot still without a place that passes `wanted`.
        auto const pass = [&open](auto&& wanted, auto&& put)
        {
            std::erase_if(open, [&](Candidate* bot) { return wanted(*bot) && put(*bot); });
        };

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

        // With twins, a bot that never had a place only fills what the others leave open.
        for (bool newcomers : {false, true})
        {
            auto const turn = [&](Candidate const& bot) { return !twins || bot.hasPlace != newcomers; };
            for (bool home : {true, false})
                pass([&](Candidate const& bot) { return turn(bot) && bot.leadsOrdinaryGuild; },
                     [&](Candidate& bot) { return plan.Put(bot, home, nullptr); });
            for (bool home : {true, false})
                pass([&](Candidate const& bot) { return turn(bot) && bot.deathKnight; },
                     [&](Candidate& bot) { return plan.Put(bot, home, nullptr); });

            pass(turn, [&](Candidate& bot) { return plan.Put(bot, true, nullptr); });

            // The rest changes bracket: the highest levels take the highest places.
            std::stable_sort(open.begin(), open.end(), [](Candidate* a, Candidate* b) { return a->level > b->level; });
            pass(turn, [&](Candidate& bot) { return plan.PutHighest(bot); });
        }
    }

    if (twins)
        MatchEliteClasses(candidates);
    AssignSlots(candidates, before);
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

std::vector<uint32> PickNext(std::vector<RosterEntry> roster, uint32 onlinePct, uint32 count, bool twins,
                             std::mt19937& rng)
{
    // What logs in at once: one bot, two twins, or a unit of elites. The shares count these, not the bots.
    struct Unit
    {
        std::vector<uint32> guids;
        bool inSet = false;
        uint32 lastOnline = 0;
    };
    struct Group
    {
        int64 members = 0;
        int64 inSet = 0;
        std::vector<Unit const*> waiting;  // the next one last
    };

    std::shuffle(roster.begin(), roster.end(), rng);
    using GroupKey = std::tuple<Role, uint8, uint8>;
    std::map<std::pair<GroupKey, uint64>, Unit> units;
    for (RosterEntry const& entry : roster)
    {
        bool const paired = twins && entry.slot != NO_SLOT;
        GroupKey const key{entry.place.role, entry.place.low, twins ? uint8(0) : entry.team};
        constexpr uint64 UNIT_KEY = uint64(1) << 32;
        uint64 const single = uint64(NO_SLOT) + 1 + entry.guid;
        Unit& unit = units[{key, paired ? entry.slot : entry.unit ? UNIT_KEY * 2 + entry.unit : single}];
        unit.guids.push_back(entry.guid);
        unit.inSet = unit.inSet || entry.inSet;
        unit.lastOnline = std::max(unit.lastOnline, entry.lastOnline);
    }

    std::map<GroupKey, Group> groups;
    for (auto const& [key, unit] : units)
    {
        Group& group = groups[key.first];
        ++group.members;
        if (unit.inSet)
            ++group.inSet;
        else
            group.waiting.push_back(&unit);
    }
    for (auto& [key, group] : groups)
    {
        std::shuffle(group.waiting.begin(), group.waiting.end(), rng);
        std::stable_sort(group.waiting.begin(), group.waiting.end(),
                         [](Unit const* a, Unit const* b) { return a->lastOnline > b->lastOnline; });
    }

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
        // A unit of elites may pass `count` by one or two bots; twins never do.
        if (!best || (twins && picks.size() + best->waiting.back()->guids.size() > count))
            break;

        Unit const* unit = best->waiting.back();
        picks.insert(picks.end(), unit->guids.begin(), unit->guids.end());
        best->waiting.pop_back();
        ++best->inSet;
    }
    return picks;
}

uint32 TwinHash(Place const& place, uint32 slot, uint32 run)
{
    uint32 hash = 2166136261u;
    for (uint32 part : {static_cast<uint32>(place.role), static_cast<uint32>(place.low), slot, run})
    {
        hash = (hash ^ part) * 16777619u;
        hash ^= hash >> 13;
        hash *= 0x85ebca6bu;
        hash ^= hash >> 16;
    }
    return hash;
}
}  // namespace TofuPopulation
