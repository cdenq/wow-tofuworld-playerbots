/*
 * Tofu Worldview: the report standard for a player's own bots. See TofuBotReport.h.
 *
 * Released under the GNU GPL v2 license, like the rest of mod-playerbots.
 */

#include "TofuBotReport.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <mutex>

#include "Player.h"
#include "Playerbots.h"
#include "Timer.h"

namespace
{
constexpr uint32 ENTRY_LIFE_MS = 60000;  // results and notes nobody took
constexpr uint32 MARK_LIFE_MS = 10000;   // Say marks nobody read

struct Left
{
    uint32 ms = 0;
    std::vector<TofuBotReport::BotResult> results;
    std::vector<TofuBotReport::Note> notes;
};

std::mutex lock;
std::map<std::pair<ObjectGuid, std::string>, std::pair<uint32, uint32>> openUntil;  // (master, key) -> (start, length)
std::map<std::pair<ObjectGuid, std::string>, Left> left;
struct Mark
{
    std::string result;
    std::string detail;
    uint32 ms = 0;
};
std::map<std::pair<ObjectGuid, std::string>, Mark> marks;  // (bot, text) -> structure

std::string Capitalized(std::string text)
{
    if (!text.empty())
        text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    return text;
}

// Expired entries go; under the lock.
void Prune(uint32 now)
{
    for (auto it = openUntil.begin(); it != openUntil.end();)
        it = getMSTimeDiff(it->second.first, now) >= it->second.second ? openUntil.erase(it) : std::next(it);
    for (auto it = left.begin(); it != left.end();)
        it = getMSTimeDiff(it->second.ms, now) >= ENTRY_LIFE_MS ? left.erase(it) : std::next(it);
    for (auto it = marks.begin(); it != marks.end();)
        it = getMSTimeDiff(it->second.ms, now) >= MARK_LIFE_MS ? marks.erase(it) : std::next(it);
}

// Texts stock playerbots says about quests without naming the quest (AcceptQuestAction, DropQuestAction,
// ShareQuestAction).
bool StockQuestReply(std::string const& text)
{
    static std::vector<std::string> const prefixes = {
        "Quest accepted",          "Quest shared",    "Quest removed",  "I have this quest",
        "I can't take this quest", "Quest completed", "Quest Available"};
    for (std::string const& prefix : prefixes)
        if (text.compare(0, prefix.size(), prefix) == 0)
            return true;
    return false;
}
}  // namespace

namespace TofuBotReport
{
std::vector<std::string> ResultLines(std::string const& label,
                                     std::vector<std::pair<std::string, std::string>> const& names,
                                     std::size_t allCount)
{
    std::vector<std::string> lines;
    std::string const head = Capitalized(label) + ": ";
    bool anyDetail = std::any_of(names.begin(), names.end(), [](auto const& n) { return !n.second.empty(); });
    if (allCount > 1 && names.size() == allCount && !anyDetail)
    {
        lines.push_back(head + "all " + std::to_string(allCount) + " bots.");
        return lines;
    }
    std::string list;
    for (auto const& [name, detail] : names)
    {
        std::string const item = detail.empty() ? name : name + " (" + detail + ")";
        std::string const piece = list.empty() ? item : ", " + item;
        if (!list.empty() && head.size() + list.size() + piece.size() + 1 > MAX_LINE)
        {
            lines.push_back(head + list + ".");
            list = item;
            continue;
        }
        list += piece;
    }
    if (!list.empty())
        lines.push_back(head + list + ".");
    return lines;
}

std::vector<std::string> Format(std::string const& action, std::string const& subject,
                                std::vector<BotResult> const& results, std::vector<Note> const& notes)
{
    std::string const what = Capitalized(subject.empty() ? action : action + " " + subject);
    std::vector<std::string> lines;

    std::vector<std::pair<std::string, std::string>> done;
    std::size_t counted = 0;
    // Other results in first-seen order, then most bots first.
    std::vector<std::pair<std::string, std::vector<std::pair<std::string, std::string>>>> failed, outside;
    auto addTo = [](auto& groups, BotResult const& r)
    {
        auto it = std::find_if(groups.begin(), groups.end(), [&r](auto const& g) { return g.first == r.result; });
        if (it == groups.end())
            groups.push_back({r.result, {{r.bot, r.detail}}});
        else
            it->second.push_back({r.bot, r.detail});
    };
    for (BotResult const& r : results)
    {
        if (!r.counted)
        {
            addTo(outside, r);
            continue;
        }
        ++counted;
        if (r.result.empty())
            done.push_back({r.bot, r.detail});
        else
            addTo(failed, r);
    }
    auto byCount = [](auto const& a, auto const& b) { return a.second.size() > b.second.size(); };
    std::stable_sort(failed.begin(), failed.end(), byCount);
    std::stable_sort(outside.begin(), outside.end(), byCount);

    if (!counted)
        lines.push_back(what + ": no eligible bots.");
    else if (done.empty())
        lines.push_back(what + ": 0/" + std::to_string(counted) + (counted == 1 ? " bot." : " bots."));
    else
    {
        std::string const head = what + ": " + std::to_string(done.size()) + "/" + std::to_string(counted) +
                                 (counted == 1 ? " bot" : " bots");
        if (done.size() == counted && counted > 1)
            lines.push_back(what + ": all " + std::to_string(counted) + " bots.");
        else
            for (std::string const& line : ResultLines(head, done))
                lines.push_back(line);
    }
    for (auto const& [result, names] : failed)
        for (std::string const& line : ResultLines(result, names))
            lines.push_back(line);
    for (auto const& [result, names] : outside)
        for (std::string const& line : ResultLines(result, names))
            lines.push_back(line);

    std::vector<std::pair<std::string, std::vector<std::pair<std::string, std::string>>>> noteGroups;
    for (Note const& note : notes)
    {
        auto it = std::find_if(noteGroups.begin(), noteGroups.end(),
                               [&note](auto const& g) { return g.first == note.label; });
        if (it == noteGroups.end())
            noteGroups.push_back({note.label, {{note.bot, note.detail}}});
        else
            it->second.push_back({note.bot, note.detail});
    }
    for (auto const& [label, names] : noteGroups)
        for (std::string const& line : ResultLines(label, names))
            lines.push_back(line);
    return lines;
}

std::string QuestKey(uint32 questId) { return "quest:" + std::to_string(questId); }

void Open(ObjectGuid master, std::string const& key, uint32 ms)
{
    uint32 const now = getMSTime();
    std::lock_guard<std::mutex> guard(lock);
    Prune(now);
    openUntil[{master, key}] = {now, ms};
}

void Close(ObjectGuid master, std::string const& key)
{
    std::lock_guard<std::mutex> guard(lock);
    openUntil.erase({master, key});
}

bool Covers(ObjectGuid master, std::string const& text)
{
    uint32 const now = getMSTime();
    std::lock_guard<std::mutex> guard(lock);
    Prune(now);
    bool anyQuest = false;
    for (auto const& [masterKey, span] : openUntil)
    {
        if (masterKey.first != master)
            continue;
        std::string const& key = masterKey.second;
        if (key.compare(0, 6, "quest:") != 0)
            continue;
        anyQuest = true;
        if (text.find("|Hquest:" + key.substr(6) + ":") != std::string::npos)
            return true;
    }
    return anyQuest && StockQuestReply(text);
}

void Add(ObjectGuid master, std::string const& key, std::string const& bot, std::string const& result,
         std::string const& detail)
{
    uint32 const now = getMSTime();
    std::lock_guard<std::mutex> guard(lock);
    Left& entry = left[{master, key}];
    if (entry.results.empty() && entry.notes.empty())
        entry.ms = now;
    // A later result for the same bot replaces the earlier one.
    std::erase_if(entry.results, [&bot](BotResult const& r) { return r.bot == bot; });
    BotResult r;
    r.bot = bot;
    r.result = result;
    r.detail = detail;
    entry.results.push_back(r);
}

void AddNote(ObjectGuid master, std::string const& key, std::string const& label, std::string const& bot,
             std::string const& detail)
{
    uint32 const now = getMSTime();
    std::lock_guard<std::mutex> guard(lock);
    Left& entry = left[{master, key}];
    if (entry.results.empty() && entry.notes.empty())
        entry.ms = now;
    entry.notes.push_back({label, bot, detail});
}

void Take(ObjectGuid master, std::string const& key, std::vector<BotResult>& results, std::vector<Note>& notes)
{
    uint32 const now = getMSTime();
    std::lock_guard<std::mutex> guard(lock);
    Prune(now);
    auto it = left.find({master, key});
    if (it == left.end())
        return;
    results = std::move(it->second.results);
    notes = std::move(it->second.notes);
    left.erase(it);
}

std::string Text(std::string const& result, std::string const& detail)
{
    return Capitalized(result) + (detail.empty() ? "" : " (" + detail + ")") + ".";
}

void Say(Player* bot, std::string const& result, std::string const& detail)
{
    PlayerbotAI* botAI = bot ? GET_PLAYERBOT_AI(bot) : nullptr;
    if (!botAI)
        return;
    std::string const text = Text(result, detail);
    {
        uint32 const now = getMSTime();
        std::lock_guard<std::mutex> guard(lock);
        Prune(now);
        marks[{bot->GetGUID(), text}] = {Capitalized(result), detail, now};
    }
    botAI->TellMaster(text);
}

bool Structure(Player* bot, std::string const& text, std::string& result, std::string& detail)
{
    if (!bot)
        return false;
    std::lock_guard<std::mutex> guard(lock);
    auto it = marks.find({bot->GetGUID(), text});
    if (it == marks.end())
        return false;
    result = it->second.result;
    detail = it->second.detail;
    marks.erase(it);
    return true;
}
}  // namespace TofuBotReport
