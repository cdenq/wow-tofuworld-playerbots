/*
 * Tofu Worldview: a hook that lets a module carry a bot's messages to its master somewhere other than a whisper.
 *
 * mod-tofubots-adjustments sets the handlers (its "Playerbots" chat channel); with no handler set, playerbots behaves
 * as stock. PlayerbotAI::TellMasterNoFacing offers every message it would whisper to Tell (answeringWhisper is true
 * when the bot is answering a whisper command of the last 2 seconds, so a handler can leave those as whispers for
 * addons such as TofuBot that read them), and PlayerbotMgr::CheckTellErrors offers its grouped error line to Notice.
 * A handler returns true when it delivered the message; playerbots then sends nothing itself.
 *
 * Released under the GNU GPL v2 license, like the rest of mod-playerbots.
 */

#ifndef _PLAYERBOT_TOFUBOTCHANNEL_H
#define _PLAYERBOT_TOFUBOTCHANNEL_H

#include <functional>
#include <string>

class Player;

namespace TofuBotChannel
{
using TellHandler =
    std::function<bool(Player* bot, Player* master, std::string const& text, bool answeringWhisper)>;
using NoticeHandler = std::function<bool(Player* master, std::string const& text)>;

// Set once at server start, before bots log in.
void SetTellHandler(TellHandler handler);
void SetNoticeHandler(NoticeHandler handler);

// True when a handler delivered the message.
bool Tell(Player* bot, Player* master, std::string const& text, bool answeringWhisper);
bool Notice(Player* master, std::string const& text);
}  // namespace TofuBotChannel

#endif
