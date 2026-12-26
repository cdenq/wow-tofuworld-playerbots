/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuEliteRules.h"

#include <algorithm>
#include <map>

namespace TofuElites
{
namespace
{
// Class IDs of the core (SharedDefines.h), repeated so that this file needs no core header.
enum ClassId : uint8
{
    WARRIOR = 1,
    PALADIN = 2,
    HUNTER = 3,
    ROGUE = 4,
    PRIEST = 5,
    DEATH_KNIGHT = 6,
    SHAMAN = 7,
    MAGE = 8,
    WARLOCK = 9,
    DRUID = 11,
};

bool CanHeal(uint8 playerClass)
{
    return playerClass == PALADIN || playerClass == PRIEST || playerClass == SHAMAN || playerClass == DRUID;
}

// Takes one member that can do the job out of `open`. A damage job goes to a class that cannot heal first.
Member* Take(std::vector<Member*>& open, Job job)
{
    auto pick = open.end();
    for (auto it = open.begin(); it != open.end(); ++it)
    {
        if (!CanDo((*it)->playerClass, job))
            continue;
        if (pick == open.end())
            pick = it;
        if (job == Job::HEALER || !CanHeal((*it)->playerClass))
        {
            pick = it;
            break;
        }
    }
    if (pick == open.end())
        return nullptr;

    Member* member = *pick;
    open.erase(pick);
    return member;
}
}  // namespace

bool CanDo(uint8 playerClass, Job job)
{
    switch (job)
    {
        case Job::HEALER:
            return CanHeal(playerClass);
        case Job::MELEE:
            return playerClass == WARRIOR || playerClass == PALADIN || playerClass == ROGUE || playerClass == DEATH_KNIGHT ||
                   playerClass == SHAMAN || playerClass == DRUID;
        case Job::RANGED:
            return playerClass == HUNTER || playerClass == PRIEST || playerClass == SHAMAN || playerClass == MAGE ||
                   playerClass == WARLOCK || playerClass == DRUID;
        default:
            return true;
    }
}

int32 SpecFor(uint8 playerClass, Job job)
{
    if (job == Job::HEALER)
        switch (playerClass)
        {
            case PALADIN:
                return 0;  // holy
            case PRIEST:
                return 0;  // discipline
            case SHAMAN:
            case DRUID:
                return 2;  // restoration
            default:
                return -1;
        }
    if (job == Job::MELEE)
        switch (playerClass)
        {
            case WARRIOR:
                return 0;  // arms
            case PALADIN:
                return 2;  // retribution
            case DEATH_KNIGHT:
                return 2;  // unholy
            case SHAMAN:
                return 1;  // enhancement
            case DRUID:
                return 3;  // cat
            default:
                return -1;  // every rogue spec is melee
        }
    if (job == Job::RANGED)
        switch (playerClass)
        {
            case PRIEST:
                return 2;  // shadow
            case SHAMAN:
                return 0;  // elemental
            case DRUID:
                return 0;  // balance
            default:
                return -1;  // every hunter, mage, and warlock spec is ranged
        }
    return -1;
}

void FormUnits(std::vector<Member>& members, std::vector<std::pair<uint32, uint32>> const& sizes, UnitShares const& shares,
               std::mt19937& rng)
{
    std::map<uint32, uint32> const wanted(sizes.begin(), sizes.end());
    std::map<uint32, std::vector<Member*>> stored;
    uint32 nextUnit = 1;
    for (auto const& [unit, size] : wanted)
        nextUnit = std::max(nextUnit, unit + 1);
    for (Member& member : members)
    {
        member.isNew = false;
        if (member.unit)
            stored[member.unit].push_back(&member);
    }

    for (auto& [unit, group] : stored)
    {
        auto const it = wanted.find(unit);
        bool keep = it != wanted.end() && it->second == group.size() && group.size() <= 3;
        for (Member* member : group)
            keep = keep && member->team == group.front()->team && CanDo(member->playerClass, member->job);
        if (keep)
            continue;
        for (Member* member : group)
        {
            member->unit = 0;
            member->job = Job::ANY;
        }
    }

    for (uint8 team = 0; team < 2; ++team)
    {
        std::vector<Member*> open;
        std::map<uint32, uint32> keptSizes;
        uint32 total = 0;
        for (Member& member : members)
        {
            if (member.team != team)
                continue;
            ++total;
            if (member.unit)
                ++keptSizes[member.unit];
            else
                open.push_back(&member);
        }
        if (open.empty())
            continue;

        std::sort(open.begin(), open.end(), [](Member* a, Member* b) { return a->guid < b->guid; });
        std::shuffle(open.begin(), open.end(), rng);

        // How many units of each size the whole team should have.
        uint32 const duoPct = std::min<uint32>(shares.duoPct, 100);
        uint32 const trioPct = std::min<uint32>(shares.trioPct, 100 - duoPct);
        double const units = total * 100.0 / (100 + duoPct + 2 * trioPct);
        int32 trios = static_cast<int32>(units * trioPct / 100.0 + 0.5);
        int32 duos = static_cast<int32>(units * duoPct / 100.0 + 0.5);
        for (auto const& [unit, size] : keptSizes)
        {
            trios -= size == 3;
            duos -= size == 2;
        }

        // Members of one new unit, or nobody when a job stays open.
        auto const form = [&](std::vector<Job> const& jobs)
        {
            std::vector<Member*> taken;
            for (Job job : jobs)
            {
                Member* member = Take(open, job);
                if (!member)
                {
                    open.insert(open.end(), taken.begin(), taken.end());
                    return false;
                }
                taken.push_back(member);
            }
            for (std::size_t i = 0; i < taken.size(); ++i)
            {
                taken[i]->unit = nextUnit;
                taken[i]->job = jobs[i];
                taken[i]->isNew = true;
            }
            ++nextUnit;
            return true;
        };

        while (trios > 0 && form({Job::HEALER, Job::MELEE, Job::RANGED}))
            --trios;
        for (bool melee = true; duos > 0; --duos, melee = !melee)
            if (!form({Job::HEALER, melee ? Job::MELEE : Job::RANGED}) && !form({Job::HEALER, melee ? Job::RANGED : Job::MELEE}))
                break;

        for (Member* member : open)
        {
            member->unit = nextUnit++;
            member->job = Job::ANY;
            member->isNew = true;
        }
    }
}

double Toll(std::vector<uint32> const& counts)
{
    if (counts.empty())
        return 0.0;

    double sum = 0.0;
    uint32 highest = 0;
    for (uint32 count : counts)
    {
        sum += count;
        highest = std::max(highest, count);
    }
    return std::max(sum / counts.size(), highest / 2.0);
}

double TenacityLimit(uint32 tenacity) { return tenacity == 0 ? 4.0 : tenacity == 1 ? 3.0 : 2.0; }

uint32 RollGearTier(bool isSolo, std::mt19937& rng)
{
    return (isSolo ? 7 : 6) + std::uniform_int_distribution<uint32>(0, 2)(rng);
}
}  // namespace TofuElites
