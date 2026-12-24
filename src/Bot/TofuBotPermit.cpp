/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuBotPermit.h"

namespace
{
thread_local uint32 permitAccount = 0;
thread_local ObjectGuid permitBot;
}  // namespace

namespace TofuBotPermit
{
ScopedLogin::ScopedLogin(uint32 masterAccountId, ObjectGuid bot)
{
    permitAccount = masterAccountId;
    permitBot = bot;
}

ScopedLogin::~ScopedLogin()
{
    permitAccount = 0;
    permitBot = ObjectGuid::Empty;
}

bool Allows(uint32 masterAccountId, ObjectGuid bot)
{
    return masterAccountId && masterAccountId == permitAccount && bot == permitBot;
}
}  // namespace TofuBotPermit
