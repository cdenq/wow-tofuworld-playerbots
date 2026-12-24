/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#ifndef _PLAYERBOT_TOFUBOTPERMIT_H
#define _PLAYERBOT_TOFUBOTPERMIT_H

#include "Define.h"
#include "ObjectGuid.h"

// Tofu: lets another module log in a character that AddPlayerBot's own rule (same account, linked account, or guild) refuses.
namespace TofuBotPermit
{
// While it lives, AddPlayerBot accepts this character for this master's account, on this thread only. Every other check of AddPlayerBot stays. The module decides who is allowed, and holds one around the AddPlayerBot call.
class ScopedLogin
{
public:
    ScopedLogin(uint32 masterAccountId, ObjectGuid bot);
    ~ScopedLogin();
    ScopedLogin(ScopedLogin const&) = delete;
    ScopedLogin& operator=(ScopedLogin const&) = delete;
};

bool Allows(uint32 masterAccountId, ObjectGuid bot);
}  // namespace TofuBotPermit

#endif
