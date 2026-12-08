/*
 * Tofu Worldview: see TofuBotChannel.h.
 *
 * Released under the GNU GPL v2 license, like the rest of mod-playerbots.
 */

#include "TofuBotChannel.h"

namespace
{
TofuBotChannel::TellHandler tellHandler;
TofuBotChannel::NoticeHandler noticeHandler;
}  // namespace

namespace TofuBotChannel
{
void SetTellHandler(TellHandler handler) { tellHandler = std::move(handler); }

void SetNoticeHandler(NoticeHandler handler) { noticeHandler = std::move(handler); }

bool Tell(Player* bot, Player* master, std::string const& text, bool answeringWhisper)
{
    return tellHandler && tellHandler(bot, master, text, answeringWhisper);
}

bool Notice(Player* master, std::string const& text) { return noticeHandler && noticeHandler(master, text); }
}  // namespace TofuBotChannel
