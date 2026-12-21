/*
 * Tofu Worldview: the report standard for a player's own bots (claude/reference/bot-reports.md in the project docs).
 *
 * A report is told by result, not by bot: one line per result, each with how many bots and which. Event reports (a
 * quest share, accept, turn-in, abandon, a quest giver errand, a hard sync) are posted once by the module that owns the
 * event; other modules acting for a bot during it leave that bot's result here (Add, Note) instead of a line of their
 * own, and every line a bot would say about an open event is held back (Covers) and written to Server.log. Ordinary
 * replies with a varying part (Say) are folded by result by the module that carries bot lines
 * (mod-tofubots-adjustments' channel).
 *
 * Text rules: the first line is "<Action> <subject>: <done>/<eligible> bots: <names>." ("all <n> bots" when all did
 * it); then "<Result>: <names>." per other result, most bots first, with a per-bot value in parentheses after a name;
 * bots that can never do it are outside the count, on their own line. Results are short phrases, capitalized, no "I".
 *
 * Released under the GNU GPL v2 license, like the rest of mod-playerbots.
 */

#ifndef _PLAYERBOT_TOFUBOTREPORT_H
#define _PLAYERBOT_TOFUBOTREPORT_H

#include <string>
#include <vector>

#include "Define.h"
#include "ObjectGuid.h"

class Player;

namespace TofuBotReport
{
// One bot's outcome. result "" = it did it. counted false = outside the count (it can never do it, or had it done
// before), shown on its own line.
struct BotResult
{
    std::string bot;
    std::string result;
    std::string detail;
    bool counted = true;
};

// Extra lines about bots that did it ("Equipped upgrades: Cents ([Sword])").
struct Note
{
    std::string label;
    std::string bot;
    std::string detail;
};

// The longest line sent (the client cuts chat messages at 255 characters).
constexpr std::size_t MAX_LINE = 240;

// "<label>: a (d), b." with "all <n> bots" when the names are all of allCount bots (more than one); split to fit.
std::vector<std::string> ResultLines(std::string const& label,
                                     std::vector<std::pair<std::string, std::string>> const& names,
                                     std::size_t allCount = 0);

// The standard lines of an event: action and subject ("Accepted", the quest link), results, notes.
std::vector<std::string> Format(std::string const& action, std::string const& subject,
                                std::vector<BotResult> const& results, std::vector<Note> const& notes = {});

// The registry key of a quest event: the master's quest id.
std::string QuestKey(uint32 questId);

// An event of the master is open: lines his bots say about it are held back until Close, or for at most ms.
void Open(ObjectGuid master, std::string const& key, uint32 ms);
void Close(ObjectGuid master, std::string const& key);

// True when the text is about an open event of the master (it names the event's quest, or it is a stock playerbots
// quest reply while a quest event is open). The carrier then holds it back. Any thread.
bool Covers(ObjectGuid master, std::string const& text);

// A bot's result or note for an event of the master, left by any module (opens nothing). Any thread.
void Add(ObjectGuid master, std::string const& key, std::string const& bot, std::string const& result,
         std::string const& detail = "");
void AddNote(ObjectGuid master, std::string const& key, std::string const& label, std::string const& bot,
             std::string const& detail = "");

// Takes what was left for the event (results by bot, notes) and forgets it. Entries older than a minute are dropped.
void Take(ObjectGuid master, std::string const& key, std::vector<BotResult>& results, std::vector<Note>& notes);

// A bot's reply with a varying part: sent to its master as "<result> (<detail>)." through the normal tell path, and
// marked so the carrier can fold replies of several bots into "<result>: a (d1), b (d2)." Bot's own thread.
void Say(Player* bot, std::string const& result, std::string const& detail = "");

// For the carrier: the result and detail Say marked this text with (and forgets the mark). False for any other text.
bool Structure(Player* bot, std::string const& text, std::string& result, std::string& detail);

// "<result> (<detail>)." as Say sends it.
std::string Text(std::string const& result, std::string const& detail);
}  // namespace TofuBotReport

#endif
