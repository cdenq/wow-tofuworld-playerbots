/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuSeek.h"

#include "Bag.h"
#include "CharacterCache.h"
#include "Chat.h"
#include "Config.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "Log.h"
#include "Mail.h"
#include "Map.h"
#include "MotionMaster.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Opcodes.h"
#include "PathGenerator.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "PlayerbotAIConfig.h"
#include "Playerbots.h"
#include "PlayerbotsDatabase.h"
#include "RBAC.h"
#include "Random.h"
#include "RandomPlayerbotMgr.h"
#include "SpellAuraDefines.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "StringFormat.h"
#include "TofuPopulation.h"
#include "TofuTemperament.h"
#include "TradeData.h"
#include "WorldPacket.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace TofuSeek
{
namespace
{
constexpr uint32 TICK_MS = 500;
constexpr uint32 ROLL_MS = 60 * IN_MILLISECONDS;       // how often a character rolls for a visit
constexpr uint32 RETRY_MS = 10 * IN_MILLISECONDS;      // how often a visit that is due looks for a visitor
constexpr uint32 ARRIVE_MS = 30 * IN_MILLISECONDS;     // for the teleport
constexpr uint32 APPROACH_MS = 240 * IN_MILLISECONDS;  // for the ride
constexpr uint32 ANSWER_MS = 120 * IN_MILLISECONDS;    // without an answer the bot leaves
constexpr uint32 AWAY_MS = 30 * IN_MILLISECONDS;       // the character may be gone this long, while no stake is down
constexpr uint32 LINE_MS = 5 * IN_MILLISECONDS;
constexpr uint32 ROLL_BACK_MS = 2500;
constexpr uint32 LEAVE_MS = 12 * IN_MILLISECONDS;
constexpr uint32 RUN_MS = 90 * IN_MILLISECONDS;
constexpr uint32 RUN_STEP_MS = 3 * IN_MILLISECONDS;
constexpr uint32 TRADE_RETRY_MS = 4 * IN_MILLISECONDS;

constexpr float SPOT_MIN = 95.0f;  // where the bot appears, in yards from the character
constexpr float SPOT_MAX = 125.0f;
constexpr float WAIT_DISTANCE = 40.0f;  // while the character fights
constexpr float TALK_DISTANCE = 6.0f;
constexpr float FOLLOW_DISTANCE = 2.5f;
constexpr float LOST_DISTANCE = 200.0f;
constexpr float GOT_AWAY_DISTANCE = 120.0f;
constexpr float WATCHED_DISTANCE = 100.0f;  // a bot with a player this close does not vanish for a visit
constexpr uint32 MOUNT_LEVEL = 20;
constexpr uint32 NO_BRACKET_WINDOW = 5;  // levels, in a zone without a bracket

constexpr uint32 FIRST_ROLL = 100;
constexpr uint32 MIN_STAKE = 1;  // copper
constexpr uint32 MIN_PURSE = 10 * SILVER;  // no death roller comes to a character with less

// How a death roller pays when it lost, in percent; the rest runs.
constexpr uint32 PAYS_FULL_PCT = 65;
constexpr uint32 PAYS_PART_PCT = 15;
constexpr uint32 PAYS_ITEM_PCT = 10;
constexpr uint32 PART_PCT = 80;
// Gray items it swears are worth as much: Bent Spoon, Rag Doll, Cracked Egg Shells, Broken I.W.I.N. Button, Broken
// U.L.O.S.E Button, Scruffy Toe Lint, A Steamy Romance Novel: Forbidden Love, Old Boot.
constexpr std::array<uint32, 8> TREASURES = {5370, 5433, 4757, 18230, 43330, 43519, 37467, 45199};

enum class Kind : uint8
{
    BUFFER,
    ROLLER,
};
constexpr char const* KIND_NAMES[] = {"buffer", "death roller"};

enum class Phase : uint8
{
    ARRIVING,     // the teleport
    APPROACHING,  // rides up
    TALKING,      // says its lines
    GREETED,      // roller: waits for any answer
    ASKED,        // roller: waits for yes or no
    TRADING,      // roller: waits for the stake
    THEIR_ROLL,
    OWN_ROLL,
    RUNNING,  // roller: off with the gold
    LEAVING,
};

// The first rank of each buff that stays on another player. `shout`: cast on the caster, given to everyone near.
struct Buff
{
    uint8 playerClass;
    uint32 firstRank;
    bool shout;
};
constexpr std::array<Buff, 16> BUFFS = {{
    {CLASS_PRIEST, 1243, false},       // Power Word: Fortitude
    {CLASS_PRIEST, 14752, false},      // Divine Spirit
    {CLASS_PRIEST, 976, false},        // Shadow Protection
    {CLASS_MAGE, 1459, false},         // Arcane Intellect
    {CLASS_DRUID, 1126, false},        // Mark of the Wild
    {CLASS_DRUID, 467, false},         // Thorns
    {CLASS_PALADIN, 19740, false},     // Blessing of Might
    {CLASS_PALADIN, 19742, false},     // Blessing of Wisdom
    {CLASS_PALADIN, 20217, false},     // Blessing of Kings
    {CLASS_WARLOCK, 5697, false},      // Unending Breath
    {CLASS_WARLOCK, 132, false},       // Detect Invisibility
    {CLASS_SHAMAN, 546, false},        // Water Walking
    {CLASS_SHAMAN, 131, false},        // Water Breathing
    {CLASS_WARRIOR, 6673, true},       // Battle Shout
    {CLASS_WARRIOR, 469, true},        // Commanding Shout
    {CLASS_DEATH_KNIGHT, 57330, true}  // Horn of Winter
}};
constexpr uint32 BLESSING_OF_MIGHT = 19740;
constexpr uint32 BLESSING_OF_WISDOM = 19742;

struct Settings
{
    bool enabled = false;
    float hoursPerVisit = 21.0f;
    uint32 maxStake = 100 * GOLD;
    uint32 weights[2] = {1, 1};  // by Kind
};

struct Visit
{
    Kind kind = Kind::BUFFER;
    Phase phase = Phase::ARRIVING;
    ObjectGuid bot;
    ObjectGuid player;
    WorldLocation home;
    std::string botName;
    uint32 playerAccount = 0;
    uint32 inPhase = 0;    // ms; does not run while the character fights
    uint32 sinceStep = 0;  // ms since the last line, trade attempt, or running step
    uint32 away = 0;       // ms the character has been out of reach
    bool following = false;
    bool greeted = false;  // it said something: the visit counts
    bool grantedTrade = false;
    bool tradeOpened = false;
    std::vector<std::string> lines;
    std::size_t line = 0;
    Buff buff{};
    SpellInfo const* spell = nullptr;
    uint32 stake = 0;  // copper, 0 until it is down
    uint32 range = FIRST_ROLL;
    bool askedTwice = false;
};

struct Input
{
    std::string text;
    uint32 rollMax = 0;
    uint32 rollResult = 0;
};

Settings g_Settings;  // written once, before any bot exists

// World thread only.
std::vector<Visit> g_Visits;
std::map<uint32, std::optional<Kind>> g_Due;  // characters a visit is due for; a kind only when forced

// Read by map threads.
std::atomic<uint32> g_SeekerCount{0};
std::shared_mutex g_SeekerMutex;
std::unordered_set<uint32> g_Seekers;
std::unordered_set<uint32> g_Visited;

std::mutex g_InputMutex;
std::unordered_map<uint32, Input> g_Input;  // what visited characters did since the last tick

using Lines = std::vector<std::string>;

std::vector<Lines> const STORIES = {
    {"Hold a moment, friend! You have the look of someone I met on this road a year ago.",
     "He shared his last loaf with me and would not take a copper for it. I never learned his name.",
     "So I pay it forward to strangers. Stand still, this will not hurt."},
    {"Ah, company! I have talked to nothing but trees since dawn.",
     "One of them talked back, mind you. We do not see eye to eye on squirrels.",
     "You were kind enough to listen, so here is something for the road."},
    {"My grandmother told me never to pass a traveler without a blessing.",
     "She also told me never to eat anything that glows, and I wish I had listened to that one first.",
     "Here, with her regards."},
    {"You there! Did a boar run past, wearing a hat? No? It was a very good hat.",
     "Three days I have followed that beast. Three days!",
     "Well, if I cannot have my hat, one of us should at least have some luck."},
    {"I heard fighting and came to see who was winning. I am glad it was you.",
     "I had a partner once who fought like that. He keeps an inn now, and says he misses the cold.",
     "Take this from me, and mind your back out there."},
    {"Easy, I mean no harm. I only wanted to see a friendly face before dark.",
     "They say the roads were safer when we were young. They said that when my father was young, too.",
     "Let me send you off properly."},
    {"By the stars, I bet a gnome five silver I would meet someone sane out here today.",
     "Please do not say anything strange until he has paid me.",
     "Here, your share of the winnings."},
    {"I am on a pilgrimage of sorts. One good deed in every land, before my knees give out.",
     "I did two in the last one by accident, so I thought I could skip this place. My conscience disagreed.",
     "Hold still. That makes it even."}};

std::vector<std::string> const BUFF_BYES = {"Safe travels, friend!", "May the road be kind to you!",
                                            "Off you go, then. Make it count!", "Fortune favor you. Farewell!"};

std::vector<std::string> const ROLLER_GREETINGS = {
    "Put the blade away, stranger, I am no soldier. Do you have a moment?",
    "Your people and mine may be at war, but dice have no banner. Are you a gambler?",
    "Ho there! You look like someone who has never lost a bet. Shall we talk?",
    "Peace, peace! I only carry dice. Would you hear me out?"};
std::vector<std::string> const ROLLER_WINS = {
    "One! Ha! Your gold was heavy, but I will manage.", "A one! My mother cried when I took up dice. If she saw me now!",
    "And there it is, the loneliest number. Thank you for your contribution!"};
std::vector<std::string> const ROLLER_PAYS = {"One. Of course it is a one. Here, a wager is a wager.",
                                              "Beaten fair and square. Take it before I change my mind."};
std::vector<std::string> const ROLLER_PAYS_PART = {
    "One! Here you are. It is a little short: there is a tax on dice where I come from.",
    "You win. Most of it is there. The rest was my dinner, and I already ate it."};
std::vector<std::string> const ROLLER_PAYS_ITEM = {
    "You win! I am out of coin, but this has been in my family for ages. It is worth at least as much, I swear it.",
    "Well played! Take this instead of the gold. A collector in Dalaran offered me double."};
std::vector<std::string> const ROLLER_RUNS = {"One? No. No, no, no. Catch me if you can!",
                                              "Look, behind you! A dragon!"};

std::string const& Pick(std::vector<std::string> const& lines) { return lines[urand(0, lines.size() - 1)]; }

uint32 Low(Player const* player) { return player->GetGUID().GetCounter(); }

ObjectGuid PlayerGuid(uint32 guid) { return ObjectGuid::Create<HighGuid::Player>(guid); }

bool IsClient(Player* player) { return IsRealPlayer(player) || IsSelfBot(player); }

std::string Money(uint32 copper)
{
    std::string text;
    auto const add = [&text](uint32 amount, char const* unit)
    {
        if (amount)
            text += (text.empty() ? "" : " ") + std::to_string(amount) + unit;
    };
    add(copper / GOLD, "g");
    add(copper % GOLD / SILVER, "s");
    add(copper % SILVER, "c");
    return text.empty() ? "nothing" : text;
}

// Null when the reason is that nothing is wrong.
char const* WhyNotNow(Player* player)
{
    if (!player->IsInWorld() || player->IsBeingTeleported())
        return "you are between places";
    if (!player->IsAlive())
        return "you are dead";
    if (player->IsGameMaster())
        return "GM mode is on";
    if (player->isAFK())
        return "you are AFK";
    if (player->IsInCombat())
        return "you are in combat";
    if (player->IsInFlight() || player->IsFlying() || player->GetVehicle() || player->GetTransport())
        return "you are not on the ground";
    if (player->IsInWater() || !player->IsOutdoors())
        return "you are in the water or indoors";
    if (player->GetTradeData() || player->duel)
        return "you are busy";
    if (player->InBattleground() || player->InBattlefield() || player->GetMap()->Instanceable())
        return "you are not in the open world";
    uint32 const mapId = player->GetMapId();
    if (mapId != 0 && mapId != 1 && mapId != 530 && mapId != 571)
        return "you are not in the open world";
    for (uint32 id : {player->GetZoneId(), player->GetAreaId()})
        if (AreaTableEntry const* area = sAreaTableStore.LookupEntry(id))
            if (area->flags & (AREA_FLAG_CAPITAL | AREA_FLAG_SANCTUARY))
                return "you are in a city or sanctuary";
    if (sPlayerbotAIConfig.IsPvpProhibited(player->GetZoneId(), player->GetAreaId()))
        return "bots keep the peace here";
    return nullptr;
}

// The visitor belongs in the zone: at least its lowest level, at most its highest or the character's own.
bool FitsZone(Player* bot, Player* player)
{
    uint32 const level = bot->GetLevel();
    auto const it = sPlayerbotAIConfig.ZoneBrackets.find(player->GetZoneId());
    if (it == sPlayerbotAIConfig.ZoneBrackets.end())
        return std::abs(int32(level) - int32(player->GetLevel())) <= int32(NO_BRACKET_WINDOW);
    return level >= it->second.first && level <= std::max<uint32>(it->second.second, player->GetLevel());
}

bool IsFree(Player* bot)
{
    PlayerbotAI* botAI = bot ? GET_PLAYERBOT_AI(bot) : nullptr;
    return botAI && bot->IsInWorld() && bot->IsAlive() && !bot->IsBeingTeleported() && !bot->IsInCombat() &&
           !bot->IsInFlight() && !bot->GetGroup() && !bot->GetTransport() && !bot->GetVehicle() && !bot->duel &&
           !bot->GetTradeData() && !bot->InBattleground() && !bot->InBattlegroundQueue() && !bot->InBattlefield() &&
           !bot->IsUsingLfg() && !bot->GetMap()->Instanceable() && !bot->IsRooted() && !botAI->HasGameClientMaster() &&
           !TofuPopulation::ChecksRestart(Low(bot)) && !botAI->HasPlayerNearby(WATCHED_DISTANCE);
}

// The strongest rank the bot knows that lands on the character, or nullptr. A shout is ranked for each receiver later.
SpellInfo const* RankFor(Player* bot, Buff const& buff, Player* player)
{
    SpellInfo const* known = nullptr;
    for (uint32 id = buff.firstRank; id; id = sSpellMgr->GetNextSpellInChain(id))
        if (bot->HasSpell(id))
            known = sSpellMgr->GetSpellInfo(id);
    return known ? known->GetAuraRankForLevel(player->GetLevel()) : nullptr;
}

bool HasBuff(Player* player, uint32 firstRank)
{
    for (uint32 id = firstRank; id; id = sSpellMgr->GetNextSpellInChain(id))
        if (player->HasAura(id))
            return true;
    return false;
}

bool PickBuff(Player* bot, Player* player, Buff& buff, SpellInfo const*& spell)
{
    std::vector<std::pair<Buff, SpellInfo const*>> choices;
    for (Buff const& candidate : BUFFS)
    {
        if (candidate.playerClass != bot->getClass() || HasBuff(player, candidate.firstRank))
            continue;
        // The blessing suits the character.
        bool const usesMana = player->getPowerType() == POWER_MANA;
        bool const fightsWithWeapons = !usesMana || player->getClass() == CLASS_HUNTER ||
                                       player->getClass() == CLASS_PALADIN;
        if ((candidate.firstRank == BLESSING_OF_WISDOM && !usesMana) ||
            (candidate.firstRank == BLESSING_OF_MIGHT && !fightsWithWeapons))
            continue;
        if (SpellInfo const* rank = RankFor(bot, candidate, player))
            choices.push_back({candidate, rank});
    }
    if (choices.empty())
        return false;
    std::tie(buff, spell) = choices[urand(0, choices.size() - 1)];
    return true;
}

// A dry spot on the ground around the character with a walkable way to it.
bool FindSpot(Player* player, float& x, float& y, float& z)
{
    Map* map = player->GetMap();
    float const start = frand(0.0f, 2.0f * float(M_PI));
    for (uint32 i = 0; i < 16; ++i)
    {
        float const angle = start + float(i) * 2.0f * float(M_PI) / 16.0f;
        float const distance = frand(SPOT_MIN, SPOT_MAX);
        x = player->GetPositionX() + std::cos(angle) * distance;
        y = player->GetPositionY() + std::sin(angle) * distance;
        z = map->GetHeight(player->GetPhaseMask(), x, y, player->GetPositionZ() + 40.0f, true, 90.0f);
        if (z <= INVALID_HEIGHT || map->IsInWater(player->GetPhaseMask(), x, y, z, player->GetCollisionHeight()))
            continue;

        PathGenerator path(player);
        if (path.CalculatePath(x, y, z) && path.GetPathType() == PATHFIND_NORMAL &&
            path.getPathLength() < SPOT_MAX * 2.0f)
            return true;
    }
    return false;
}

// The slowest ground mount will do; without one it runs.
void Mount(Player* bot)
{
    if (bot->IsMounted() || bot->GetLevel() < MOUNT_LEVEL || !bot->IsOutdoors() || bot->IsInWater())
        return;

    for (auto const& [id, spell] : bot->GetSpellMap())
    {
        if (spell->State == PLAYERSPELL_REMOVED || !spell->Active)
            continue;
        SpellInfo const* info = sSpellMgr->GetSpellInfo(id);
        if (!info || info->IsPassive() || info->Effects[0].ApplyAuraName != SPELL_AURA_MOUNTED)
            continue;
        if (info->HasAura(SPELL_AURA_MOD_INCREASE_MOUNTED_FLIGHT_SPEED))
            continue;
        bot->CastSpell(bot, id, true);
        return;
    }
}

void Dismount(Player* bot)
{
    if (bot->IsMounted())
        bot->RemoveAurasByType(SPELL_AURA_MOUNTED);
}

void Whisper(Player* bot, Player* player, std::string const& text) { bot->Whisper(text, LANG_UNIVERSAL, player); }

void Say(Player* bot, std::string const& text) { bot->Say(text, LANG_UNIVERSAL); }

void SetPvP(Player* bot, bool on)
{
    if (on)
        bot->SetPlayerFlag(PLAYER_FLAGS_IN_PVP);
    else
        bot->RemovePlayerFlag(PLAYER_FLAGS_IN_PVP);
    bot->UpdatePvP(on, true);
}

void SetTradePermission(Visit& visit, Player* bot, bool on)
{
    // HasPermission also loads the permissions of a session that has none yet.
    if (on == visit.grantedTrade || (on && bot->GetSession()->HasPermission(rbac::RBAC_PERM_ALLOW_TWO_SIDE_TRADE)))
        return;
    rbac::RBACData* permissions = bot->GetSession()->GetRBACData();
    if (!permissions)
        return;
    // Without a realm: in memory only.
    if (on)
        permissions->GrantPermission(rbac::RBAC_PERM_ALLOW_TWO_SIDE_TRADE);
    else
        permissions->RevokePermission(rbac::RBAC_PERM_ALLOW_TWO_SIDE_TRADE);
    permissions->RecalculatePermissions();
    visit.grantedTrade = on;
}

void CancelTrade(Player* bot)
{
    if (bot->GetTradeData())
        bot->TradeCancel(true);
}

// Whoever logs out or crashes with a stake down gets it back at the next start (Load).
void SaveStake(uint32 player, uint32 stake)
{
    PlayerbotsDatabase.DirectExecute(
        Acore::StringFormat("REPLACE INTO playerbots_tofu_seek_stake (guid, stake) VALUES ({}, {})", player, stake));
}

void ClearStake(Visit& visit)
{
    if (!visit.stake)
        return;
    visit.stake = 0;
    PlayerbotsDatabase.DirectExecute(Acore::StringFormat("DELETE FROM playerbots_tofu_seek_stake WHERE guid = {}",
                                                         visit.player.GetCounter()));
}

void SendMail(ObjectGuid to, uint32 fromBot, std::string const& subject, std::string const& body, uint32 money,
              Item* item = nullptr)
{
    CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
    MailDraft draft(subject, body);
    if (money)
        draft.AddMoney(money);
    if (item)
    {
        item->SaveToDB(trans);
        draft.AddItem(item);
    }
    draft.SendMailTo(trans, MailReceiver(ObjectAccessor::FindConnectedPlayer(to), to.GetCounter()),
                     MailSender(MAIL_NORMAL, fromBot));
    CharacterDatabase.CommitTransaction(trans);
}

void Refund(Visit& visit)
{
    if (!visit.stake)
        return;
    SendMail(visit.player, visit.bot.GetCounter(), "Your stake",
             "Something called me away before the game was over. Here is your stake back. Another time!\n\n" +
                 visit.botName,
             visit.stake);
    ClearStake(visit);
}

// The winner's gold, straight from hand to hand, by mail when the purse is full.
void Pay(Visit const& visit, Player* bot, Player* player, uint32 amount)
{
    bot->ModifyMoney(-int32(std::min(bot->GetMoney(), amount)));
    if (player->ModifyMoney(int32(amount), false))
        ChatHandler(player->GetSession()).PSendSysMessage("{} hands you {}.", visit.botName, Money(amount));
    else
        SendMail(visit.player, visit.bot.GetCounter(), "Your winnings", "Your purse was full.\n\n" + visit.botName, amount);
}

void GiveTreasure(Visit const& visit, Player* player)
{
    uint32 const entry = TREASURES[urand(0, TREASURES.size() - 1)];
    ItemPosCountVec dest;
    if (player->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, entry, 1) == EQUIP_ERR_OK)
    {
        if (Item* item = player->StoreNewItem(dest, entry, true))
            player->SendNewItem(item, 1, true, false);
    }
    else if (Item* item = Item::CreateItem(entry, 1, player))
        SendMail(visit.player, visit.bot.GetCounter(), "Your prize", "Worth every copper, I promise.\n\n" + visit.botName,
                 0, item);
}

void SetPhase(Visit& visit, Phase phase)
{
    visit.phase = phase;
    visit.inPhase = 0;
    visit.sinceStep = 0;
}

void Follow(Visit& visit, Player* bot, Player* player, bool on)
{
    if (visit.following == on)
        return;
    visit.following = on;
    bot->GetMotionMaster()->Clear();
    if (on)
        bot->GetMotionMaster()->MoveFollow(player, FOLLOW_DISTANCE, 0.0f, MOTION_SLOT_ACTIVE, false, false);
    else
    {
        bot->StopMoving();
        bot->GetMotionMaster()->MoveIdle();
    }
}

// One stretch away from the character, on the ground.
void MoveAway(Player* bot, Player* player, float distance)
{
    float angle = player && player->GetMapId() == bot->GetMapId() ? player->GetAngle(bot) : bot->GetOrientation();
    angle += frand(-0.4f, 0.4f);
    float const x = bot->GetPositionX() + std::cos(angle) * distance;
    float const y = bot->GetPositionY() + std::sin(angle) * distance;
    float z = bot->GetPositionZ();
    bot->UpdateAllowedPositionZ(x, y, z);
    bot->GetMotionMaster()->Clear();
    bot->GetMotionMaster()->MovePoint(0, x, y, z, FORCED_MOVEMENT_RUN);
}

void StartLeaving(Visit& visit, Player* bot, Player* player)
{
    CancelTrade(bot);
    SetTradePermission(visit, bot, false);
    visit.following = false;
    Mount(bot);
    MoveAway(bot, player, 60.0f);
    SetPhase(visit, Phase::LEAVING);
}

// The bot goes back to its own life. `home`: where it came from.
void Release(Visit& visit, Player* bot, bool home)
{
    {
        std::unique_lock lock(g_SeekerMutex);
        g_Seekers.erase(visit.bot.GetCounter());
        g_Visited.erase(visit.player.GetCounter());
        g_SeekerCount = g_Seekers.size();
    }
    {
        std::lock_guard lock(g_InputMutex);
        g_Input.erase(visit.player.GetCounter());
    }
    if (!bot)
        return;

    CancelTrade(bot);
    SetTradePermission(visit, bot, false);
    bot->SetImmuneToNPC(false);
    if (!bot->IsInWorld() || bot->IsBeingTeleported())
        return;
    bot->GetMotionMaster()->Clear();
    if (home && bot->IsAlive() && !bot->GetGroup())
        bot->TeleportTo(visit.home);
    if (PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot))
    {
        botAI->rpgInfo.ChangeToIdle();
        botAI->Reset(true);
    }
}

// Tries to start a visit. Returns why not, or nothing.
std::string Start(Player* player, std::optional<Kind> forced)
{
    if (char const* reason = WhyNotNow(player))
        return reason;

    struct Choice
    {
        Player* bot;
        Buff buff;
        SpellInfo const* spell;
    };
    std::vector<Choice> choices[2];
    for (uint32 guid : sRandomPlayerbotMgr.TofuBotSet())
    {
        if (!TofuPopulation::HasRole(guid, TofuPopulation::Role::NORMAL))
            continue;
        Player* bot = ObjectAccessor::FindPlayer(PlayerGuid(guid));
        if (!bot || IsSeeking(bot) || !FitsZone(bot, player) || !IsFree(bot))
            continue;

        if (bot->GetTeamId() != player->GetTeamId())
            choices[1].push_back({bot, {}, nullptr});
        else
        {
            Choice choice{bot, {}, nullptr};
            if (PickBuff(bot, player, choice.buff, choice.spell))
                choices[0].push_back(choice);
        }
    }
    if (player->GetMoney() < MIN_PURSE)
        choices[1].clear();

    uint32 weights[2];
    for (uint32 i = 0; i < 2; ++i)
        weights[i] = choices[i].empty() || (forced && uint32(*forced) != i) ? 0 : forced ? 1 : g_Settings.weights[i];
    if (!(weights[0] + weights[1]))
        return "no bot that fits this zone is free";
    uint32 const kind = urand(1, weights[0] + weights[1]) <= weights[0] ? 0 : 1;

    float x, y, z;
    if (!FindSpot(player, x, y, z))
        return "there is no good way to ride up to you here";

    Choice const& choice = choices[kind][urand(0, choices[kind].size() - 1)];
    Player* bot = choice.bot;

    Visit visit;
    visit.kind = Kind(kind);
    visit.bot = bot->GetGUID();
    visit.player = player->GetGUID();
    visit.playerAccount = player->GetSession()->GetAccountId();
    visit.botName = bot->GetName();
    visit.home = bot->GetWorldLocation();
    visit.buff = choice.buff;
    visit.spell = choice.spell;
    if (visit.kind == Kind::BUFFER)
        visit.lines = STORIES[urand(0, STORIES.size() - 1)];
    else
        visit.lines = {Pick(ROLLER_GREETINGS)};

    {
        std::unique_lock lock(g_SeekerMutex);
        g_Seekers.insert(visit.bot.GetCounter());
        g_Visited.insert(visit.player.GetCounter());
        g_SeekerCount = g_Seekers.size();
    }
    bot->GetMotionMaster()->Clear();
    bot->StopMoving();
    if (bot->IsNonMeleeSpellCast(false))
        bot->InterruptNonMeleeSpells(false);
    // Buffs and mounts need its own shape; its AI, which would change it, is off.
    if (bot->IsInDisallowedMountForm())
        bot->RemoveAurasByType(SPELL_AURA_MOD_SHAPESHIFT);
    if (!bot->IsStandState())
        bot->SetStandState(UNIT_STAND_STATE_STAND);
    // Nothing on the way may start a fight: no monster or guard sees it, and no player may attack it.
    bot->SetImmuneToNPC(true);
    SetPvP(bot, false);
    if (!bot->TeleportTo(player->GetMapId(), x, y, z, Position(x, y).GetAngle(player->GetPositionX(), player->GetPositionY())))
    {
        Release(visit, bot, false);
        return "the bot could not travel";
    }

    LOG_INFO("playerbots", "TofuSeek: {} (level {}) visits {} (level {}) in zone {} as {}{}.", bot->GetName(),
             bot->GetLevel(), player->GetName(), player->GetLevel(), player->GetZoneId(), KIND_NAMES[kind],
             visit.spell ? Acore::StringFormat(" with spell {}", visit.spell->Id) : "");
    g_Visits.push_back(std::move(visit));
    return "";
}

Input TakeInput(ObjectGuid player)
{
    std::lock_guard lock(g_InputMutex);
    auto const it = g_Input.find(player.GetCounter());
    if (it == g_Input.end())
        return {};
    Input input = std::move(it->second);
    g_Input.erase(it);
    return input;
}

enum class Answer : uint8
{
    NONE,
    YES,
    NO,
    UNCLEAR,
};

Answer Read(std::string const& text)
{
    if (text.empty())
        return Answer::NONE;

    static std::set<std::string> const YES = {"yes", "y", "yea", "yeah", "yep", "yup", "sure", "ok", "okay", "aye", "deal", "ye"};
    static std::set<std::string> const NO = {"no", "n", "nah", "nope", "never", "nay", "pass"};
    std::string word;
    for (char c : text + " ")
    {
        if (std::isalpha(static_cast<unsigned char>(c)))
        {
            word += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            continue;
        }
        if (YES.contains(word))
            return Answer::YES;
        if (NO.contains(word))
            return Answer::NO;
        word.clear();
    }
    return Answer::UNCLEAR;
}

void CastBuff(Visit const& visit, Player* bot, Player* player)
{
    // It knows the spell; only the cost, the reagent, and a cooldown must not stop it.
    constexpr TriggerCastFlags FLAGS = TriggerCastFlags(TRIGGERED_IGNORE_POWER_AND_REAGENT_COST |
                                                        TRIGGERED_IGNORE_SPELL_AND_CATEGORY_CD | TRIGGERED_IGNORE_GCD);
    if (!visit.buff.shout)
    {
        bot->CastSpell(player, visit.spell, FLAGS);
        return;
    }

    SpellInfo const* known = nullptr;
    for (uint32 id = visit.buff.firstRank; id; id = sSpellMgr->GetNextSpellInChain(id))
        if (bot->HasSpell(id))
            known = sSpellMgr->GetSpellInfo(id);
    if (!known)
        return;
    bot->CastSpell(bot, known, FLAGS);

    // A shout only reaches its own party, so everyone friendly in its range gets the buff from here.
    float const range = std::max(30.0f, known->Effects[0].CalcRadius(bot));
    for (auto const& ref : bot->GetMap()->GetPlayers())
    {
        Player* other = ref.GetSource();
        if (!other || other == bot || !other->IsInWorld() || !other->IsAlive() || !bot->IsWithinDistInMap(other, range) ||
            !other->InSamePhase(bot) || !bot->IsFriendlyTo(other))
            continue;
        SpellInfo const* rank = known->GetAuraRankForLevel(other->GetLevel());
        if (rank && !other->HasAura(rank->Id))
            bot->AddAura(rank->Id, other);
    }
}

void OpenTrade(Player* bot, Player* player)
{
    WorldPacket packet(CMSG_INITIATE_TRADE, 8);
    packet << player->GetGUID();
    bot->GetSession()->HandleInitiateTradeOpcode(packet);
}

// The character accepted: takes the gold when the offer is right. True when the stake is down.
bool TakeStake(Visit& visit, Player* bot, Player* player)
{
    TradeData* theirs = player->GetTradeData();
    if (!theirs || theirs->GetTrader() != bot || !theirs->IsAccepted())
        return false;

    std::string problem;
    for (uint8 slot = 0; slot < TRADE_SLOT_COUNT; ++slot)
        if (theirs->GetItem(TradeSlots(slot)))
            problem = "Only gold, friend. Keep your things.";
    uint32 const gold = theirs->GetMoney();
    if (gold < MIN_STAKE)
        problem = "An empty hand is no stake. Put some gold in.";
    else if (gold > g_Settings.maxStake)
        problem = Acore::StringFormat("Too rich for me! {} at the most.", Money(g_Settings.maxStake));
    if (!problem.empty())
    {
        Whisper(bot, player, problem);
        theirs->SetAccepted(false);
        return false;
    }

    uint32 const before = bot->GetMoney();
    WorldPacket packet(CMSG_ACCEPT_TRADE, 4);
    packet << theirs->GetServerStateIndex();
    bot->GetSession()->HandleAcceptTradeOpcode(packet);
    if (bot->GetTradeData() || bot->GetMoney() != before + gold)
        return false;
    visit.stake = gold;
    SaveStake(visit.player.GetCounter(), gold);
    return true;
}

// What the bot rolls is shown to the character only.
uint32 RollFor(Player* bot, Player* player, uint32 range)
{
    uint32 const result = urand(1, range);
    WorldPacket packet(MSG_RANDOM_ROLL, 4 + 4 + 4 + 8);
    packet << uint32(1) << range << result << bot->GetGUID();
    player->SendDirectMessage(&packet);
    return result;
}

void Log(Visit const& visit, char const* outcome)
{
    LOG_INFO("playerbots", "TofuSeek: {} and character {}: {}{}.", visit.botName, visit.player.GetCounter(), outcome,
             visit.stake ? ", stake " + Money(visit.stake) : "");
}

void BotLost(Visit& visit, Player* bot, Player* player)
{
    uint32 roll = urand(0, 99);
    if (roll < PAYS_FULL_PCT)
    {
        Log(visit, "lost and pays");
        Say(bot, Pick(ROLLER_PAYS));
        Pay(visit, bot, player, visit.stake * 2);
    }
    else if ((roll -= PAYS_FULL_PCT) < PAYS_PART_PCT)
    {
        Log(visit, "lost and pays a part");
        Say(bot, Pick(ROLLER_PAYS_PART));
        Pay(visit, bot, player, std::max<uint32>(1, visit.stake * 2 / 100 * PART_PCT + visit.stake * 2 % 100 * PART_PCT / 100));
    }
    else if ((roll -= PAYS_PART_PCT) < PAYS_ITEM_PCT)
    {
        Log(visit, "lost and pays with a treasure");
        Say(bot, Pick(ROLLER_PAYS_ITEM));
        GiveTreasure(visit, player);
    }
    else
    {
        Log(visit, "lost and runs");
        Say(bot, Pick(ROLLER_RUNS));
        Follow(visit, bot, player, false);
        SetTradePermission(visit, bot, false);
        SetPvP(bot, true);
        SetPhase(visit, Phase::RUNNING);
        visit.sinceStep = RUN_STEP_MS;
        return;
    }
    ClearStake(visit);
    StartLeaving(visit, bot, player);
}

void PlayerLost(Visit& visit, Player* bot, Player* player, std::string const& line)
{
    Log(visit, "won the stake");
    ClearStake(visit);
    Say(bot, line);
    StartLeaving(visit, bot, player);
}

// One tick with both of them there and the character out of combat.
void Talk(Visit& visit, Player* bot, Player* player)
{
    Input const input = TakeInput(visit.player);
    switch (visit.phase)
    {
        case Phase::TALKING:
            if (visit.inPhase > TICK_MS && visit.sinceStep < LINE_MS)
                return;
            visit.sinceStep = 0;
            if (visit.line < visit.lines.size())
            {
                visit.greeted = true;
                Say(bot, visit.lines[visit.line++]);
                if (visit.kind == Kind::ROLLER)
                    SetPhase(visit, Phase::GREETED);
            }
            else if (visit.line == visit.lines.size())
            {
                ++visit.line;
                visit.sinceStep = LINE_MS / 2;
                CastBuff(visit, bot, player);
            }
            else
            {
                Say(bot, Pick(BUFF_BYES));
                StartLeaving(visit, bot, player);
            }
            return;

        case Phase::GREETED:
            if (Read(input.text) == Answer::NO)
            {
                Say(bot, "No harm done. Safe travels!");
                StartLeaving(visit, bot, player);
            }
            else if (!input.text.empty())
            {
                Whisper(bot, player,
                        Acore::StringFormat("Do you know the death roll? You put up a stake, I match it, up to {}. You "
                                            "start with /roll {}, I roll up to whatever you got, and so on. Whoever rolls "
                                            "a 1 loses, the other takes it all. Are you in? Reply yes or no.",
                                            Money(g_Settings.maxStake), FIRST_ROLL));
                SetPhase(visit, Phase::ASKED);
            }
            return;

        case Phase::ASKED:
            switch (Read(input.text))
            {
                case Answer::YES:
                    Whisper(bot, player, "Good! Put your stake in the trade window and accept.");
                    SetTradePermission(visit, bot, true);
                    SetPhase(visit, Phase::TRADING);
                    visit.sinceStep = TRADE_RETRY_MS;
                    break;
                case Answer::NO:
                    Say(bot, "Wise, or no fun at all. Farewell!");
                    StartLeaving(visit, bot, player);
                    break;
                case Answer::UNCLEAR:
                    if (!visit.askedTwice)
                        Whisper(bot, player, "A plain yes or no will do.");
                    visit.askedTwice = true;
                    break;
                default:
                    break;
            }
            return;

        case Phase::TRADING:
            if (TakeStake(visit, bot, player))
            {
                SetTradePermission(visit, bot, false);
                Whisper(bot, player,
                        Acore::StringFormat("{} each, winner takes it all. You start: /roll {}", Money(visit.stake),
                                            FIRST_ROLL));
                visit.range = FIRST_ROLL;
                SetPhase(visit, Phase::THEIR_ROLL);
            }
            else if (Read(input.text) == Answer::NO)
            {
                Say(bot, "Cold feet? It happens to the best. Farewell!");
                StartLeaving(visit, bot, player);
            }
            else if (!bot->GetTradeData() && visit.tradeOpened)
            {
                Say(bot, "Cold feet? It happens to the best. Farewell!");
                StartLeaving(visit, bot, player);
            }
            else if (!bot->GetTradeData() && visit.sinceStep >= TRADE_RETRY_MS)
            {
                visit.sinceStep = 0;
                OpenTrade(bot, player);
                visit.tradeOpened = bot->GetTradeData() != nullptr;
            }
            return;

        case Phase::THEIR_ROLL:
            if (!input.rollMax)
                return;
            if (input.rollMax != visit.range)
            {
                Whisper(bot, player, Acore::StringFormat("Not that one. Your roll is /roll {}", visit.range));
                return;
            }
            if (input.rollResult == 1)
            {
                PlayerLost(visit, bot, player, Pick(ROLLER_WINS));
                return;
            }
            visit.range = input.rollResult;
            SetPhase(visit, Phase::OWN_ROLL);
            return;

        case Phase::OWN_ROLL:
        {
            if (visit.inPhase < ROLL_BACK_MS)
                return;
            uint32 const result = RollFor(bot, player, visit.range);
            if (result == 1)
            {
                BotLost(visit, bot, player);
                return;
            }
            visit.range = result;
            Whisper(bot, player, Acore::StringFormat("Your turn: /roll {}", visit.range));
            SetPhase(visit, Phase::THEIR_ROLL);
            return;
        }

        default:
            return;
    }
}

// One tick of a visit. False when it is over.
bool Tick(Visit& visit)
{
    Player* bot = ObjectAccessor::FindConnectedPlayer(visit.bot);
    Player* player = ObjectAccessor::FindConnectedPlayer(visit.player);
    if (!bot)
    {
        Refund(visit);
        Release(visit, nullptr, false);
        return false;
    }

    visit.inPhase += TICK_MS;
    visit.sinceStep += TICK_MS;

    if (bot->IsBeingTeleported() || !bot->IsInWorld())
    {
        if (visit.phase == Phase::ARRIVING && visit.inPhase < ARRIVE_MS)
            return true;
        if (visit.phase == Phase::LEAVING && visit.inPhase < LEAVE_MS + ARRIVE_MS)
            return true;
        Refund(visit);
        Release(visit, bot, false);
        return false;
    }

    if (visit.phase == Phase::RUNNING)
    {
        if (!bot->IsAlive())
        {
            SendMail(visit.player, visit.bot.GetCounter(), "I am sorry",
                     "You were faster, and I had it coming. Here is everything I owe you. No hard feelings?\n\n" +
                         visit.botName,
                     visit.stake * 2);
            Log(visit, "was caught and mails the winnings");
            ClearStake(visit);
            Release(visit, bot, false);
            return false;
        }
        bool const inReach = player && player->IsInWorld() && player->GetMapId() == bot->GetMapId() &&
                          bot->IsWithinDistInMap(player, GOT_AWAY_DISTANCE);
        if (!inReach || visit.inPhase >= RUN_MS)
        {
            Log(visit, "got away");
            ClearStake(visit);
            Release(visit, bot, true);
            return false;
        }
        if (visit.sinceStep >= RUN_STEP_MS)
        {
            visit.sinceStep = 0;
            MoveAway(bot, player, 30.0f);
        }
        return true;
    }

    // A PvP realm or enemy land would flag it again, and a hit would end the visit.
    if (bot->IsPvP())
        SetPvP(bot, false);

    // Another module took it (a group, a battleground), or somebody killed it after all.
    if (!bot->IsAlive() || bot->GetGroup() || bot->InBattleground() || bot->IsInCombat())
    {
        Refund(visit);
        Release(visit, bot, false);
        return false;
    }

    if (visit.phase == Phase::LEAVING)
    {
        if (visit.inPhase < LEAVE_MS)
            return true;
        Release(visit, bot, true);
        return false;
    }

    bool const reachable = player && player->IsInWorld() && !player->IsBeingTeleported() && player->IsAlive() &&
                           player->GetMapId() == bot->GetMapId() && !player->IsInFlight() &&
                           bot->IsWithinDistInMap(player, LOST_DISTANCE);
    if (visit.phase == Phase::ARRIVING)
    {
        SetPhase(visit, Phase::APPROACHING);
        Mount(bot);
    }

    if (!reachable)
    {
        Follow(visit, bot, player, false);
        visit.away += TICK_MS;
        if (visit.away < (visit.stake ? ANSWER_MS : AWAY_MS))
            return true;
        if (visit.stake)
        {
            // The rules of the game: who leaves the table forfeits.
            Log(visit, "won, the character left");
            ClearStake(visit);
        }
        else if (!visit.greeted && player)
            g_Due.try_emplace(visit.player.GetCounter(), std::nullopt);  // nobody noticed it: the visit is still due
        StartLeaving(visit, bot, nullptr);
        return true;
    }
    visit.away = 0;

    // It keeps out of the character's fights, and the clock stands still.
    if (player->IsInCombat())
    {
        visit.inPhase -= TICK_MS;
        visit.sinceStep -= std::min(visit.sinceStep, TICK_MS);
        CancelTrade(bot);
        visit.tradeOpened = false;
        if (visit.phase == Phase::APPROACHING)
            Follow(visit, bot, player, !bot->IsWithinDistInMap(player, WAIT_DISTANCE));
        else
            Follow(visit, bot, player, false);
        return true;
    }

    Follow(visit, bot, player, true);
    if (visit.phase == Phase::APPROACHING)
    {
        if (bot->IsWithinDistInMap(player, TALK_DISTANCE))
        {
            Dismount(bot);
            bot->SetFacingToObject(player);
            SetPhase(visit, Phase::TALKING);
        }
        else if (visit.inPhase >= APPROACH_MS)
        {
            g_Due.try_emplace(visit.player.GetCounter(), std::nullopt);
            StartLeaving(visit, bot, player);
        }
        return true;
    }

    if (visit.inPhase >= ANSWER_MS)
    {
        if (visit.stake)
            PlayerLost(visit, bot, player, "Too slow! A stake left on the table is mine. Those are the rules.");
        else
        {
            Say(bot, "I see you are busy. Another time, then!");
            StartLeaving(visit, bot, player);
        }
        return true;
    }

    Talk(visit, bot, player);
    return true;
}

// Every character a human plays that is in the world.
std::vector<Player*> Clients()
{
    std::vector<Player*> clients;
    for (auto const& [id, session] : sWorldSessionMgr->GetAllSessions())
        if (Player* player = session ? session->GetPlayer() : nullptr)
            if (player->IsInWorld() && IsClient(player))
                clients.push_back(player);
    return clients;
}

// The stakes that were down when the server stopped.
void RefundOldStakes()
{
    QueryResult result = PlayerbotsDatabase.Query("SELECT guid, stake FROM playerbots_tofu_seek_stake");
    if (!result)
        return;
    do
    {
        Field* fields = result->Fetch();
        ObjectGuid const player = PlayerGuid(fields[0].Get<uint32>());
        uint32 const stake = fields[1].Get<uint32>();
        std::string name;
        if (sCharacterCache->GetCharacterNameByGuid(player, name))
        {
            // From the character itself: the bot it played against is not known any more.
            SendMail(player, player.GetCounter(), "Your stake",
                     "The world went dark before your death roll was over. Here is your stake back.", stake);
            LOG_INFO("server.loading", "TofuSeek: mailed {} its stake of {} from before the restart.", name, Money(stake));
        }
    } while (result->NextRow());
    PlayerbotsDatabase.DirectExecute("DELETE FROM playerbots_tofu_seek_stake");
}
}  // namespace

void Load()
{
    static bool loaded = false;
    if (loaded)
        return;
    loaded = true;

    Settings& settings = g_Settings;
    settings.enabled = sConfigMgr->GetOption<bool>("Playerbots.TofuSeek.Enable", false);
    if (settings.enabled && !TofuPopulation::Enabled())
    {
        LOG_ERROR("server.loading", "TofuSeek: needs Playerbots.TofuPopulation.Enable = 1; it stays off.");
        settings.enabled = false;
    }
    settings.hoursPerVisit = std::clamp(sConfigMgr->GetOption<float>("Playerbots.TofuSeek.HoursPerVisit", 21.0f), 0.1f, 10000.0f);
    settings.maxStake =
        std::clamp<uint32>(sConfigMgr->GetOption<uint32>("Playerbots.TofuSeek.MaxStakeGold", 100), 1, 10000) * GOLD;
    settings.weights[0] = std::min<uint32>(1000, sConfigMgr->GetOption<uint32>("Playerbots.TofuSeek.BufferWeight", 1));
    settings.weights[1] = std::min<uint32>(1000, sConfigMgr->GetOption<uint32>("Playerbots.TofuSeek.RollerWeight", 1));
    if (settings.enabled)
        LOG_INFO("server.loading", "TofuSeek: enabled, one visit per {} hours played by a character.", settings.hoursPerVisit);
    else
        LOG_INFO("server.loading", "TofuSeek: disabled.");
}

bool IsSeeking(Player* bot)
{
    if (!bot || !g_SeekerCount)
        return false;
    std::shared_lock lock(g_SeekerMutex);
    return g_Seekers.contains(bot->GetGUID().GetCounter());
}

void Update(uint32 diff)
{
    // Also while visits are off, or a stake from before would be lost.
    static bool refunded = false;
    if (!refunded)
    {
        refunded = true;
        RefundOldStakes();
    }
    if (!g_Settings.enabled)
        return;

    static uint32 sinceTick = 0;
    static uint32 sinceRoll = 0;
    static uint32 sinceTry = 0;
    sinceTick += diff;
    sinceRoll += diff;
    sinceTry += diff;
    if (sinceTick < TICK_MS)
        return;
    sinceTick = 0;

    std::erase_if(g_Visits, [](Visit& visit) { return !Tick(visit); });

    if (sinceRoll >= ROLL_MS)
    {
        sinceRoll = 0;
        for (Player* player : Clients())
            if (!player->isAFK() && !player->IsGameMaster() && frand(0.0f, 1.0f) < 1.0f / (g_Settings.hoursPerVisit * 60.0f))
                g_Due.try_emplace(Low(player), std::nullopt);
    }

    if (sinceTry >= RETRY_MS && !g_Due.empty())
    {
        sinceTry = 0;
        std::erase_if(g_Due,
                      [](auto const& due)
                      {
                          Player* player = ObjectAccessor::FindConnectedPlayer(PlayerGuid(due.first));
                          if (!player)
                              return true;
                          // One visitor at a time.
                          for (Visit const& visit : g_Visits)
                              if (visit.player == player->GetGUID())
                                  return false;
                          return Start(player, due.second).empty();
                      });
    }
}

void OnPacketReceived(WorldSession* session, WorldPacket const& packet)
{
    if (!g_SeekerCount || packet.GetOpcode() != CMSG_MESSAGECHAT)
        return;
    Player* player = session->GetPlayer();
    if (!player || !player->IsInWorld())
        return;
    {
        std::shared_lock lock(g_SeekerMutex);
        if (!g_Visited.contains(Low(player)))
            return;
    }

    WorldPacket copy(packet);
    copy.rpos(0);
    uint32 type = 0;
    uint32 language = 0;
    std::string to;
    std::string text;
    if (copy.size() < 9)
        return;
    copy >> type >> language;
    if (language == uint32(LANG_ADDON))
        return;
    if (type == CHAT_MSG_WHISPER)
        copy >> to >> text;
    else if (type == CHAT_MSG_SAY || type == CHAT_MSG_YELL)
        copy >> text;
    if (text.empty())
        return;
    if (!to.empty())
    {
        Player* bot = ObjectAccessor::FindPlayerByName(to, false);
        if (!bot || !IsSeeking(bot))
            return;
    }

    std::lock_guard lock(g_InputMutex);
    g_Input[Low(player)].text = text;
}

void OnPacketSent(WorldSession* session, WorldPacket const& packet)
{
    if (!g_SeekerCount || packet.GetOpcode() != MSG_RANDOM_ROLL || packet.size() < 20)
        return;
    Player* player = session->GetPlayer();
    if (!player)
        return;

    WorldPacket copy(packet);
    copy.rpos(0);
    uint32 minimum = 0;
    uint32 maximum = 0;
    uint32 result = 0;
    ObjectGuid roller;
    copy >> minimum >> maximum >> result >> roller;
    if (roller != player->GetGUID() || minimum != 1)
        return;
    {
        std::shared_lock lock(g_SeekerMutex);
        if (!g_Visited.contains(Low(player)))
            return;
    }

    // The first roll of a turn counts.
    std::lock_guard lock(g_InputMutex);
    Input& input = g_Input[Low(player)];
    if (input.rollMax)
        return;
    input.rollMax = maximum;
    input.rollResult = result;
}

std::string Force(Player* player, std::string const& event)
{
    if (!g_Settings.enabled)
        return "Visits are off (Playerbots.TofuSeek.Enable = 0).";

    std::optional<Kind> kind;
    if (event == "buffer")
        kind = Kind::BUFFER;
    else if (event == "roller")
        kind = Kind::ROLLER;
    else if (!event.empty())
        return "The events are buffer and roller.";

    for (Visit const& visit : g_Visits)
        if (visit.player == player->GetGUID())
            return "Someone is already on the way: " + visit.botName + ".";

    std::string const reason = Start(player, kind);
    return reason.empty() ? "On the way: " + g_Visits.back().botName + "." : "No visit now: " + reason + ".";
}
}  // namespace TofuSeek
