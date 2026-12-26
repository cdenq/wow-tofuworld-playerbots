/*
 * Tofu Worldview: support for mod-autonomous-altbots (Tofu fork).
 *
 * An "autonomous alt" is an ordinary player character that its owner has enrolled with `.autoalt start`. While no
 * client is driving it, mod-autonomous-altbots logs it in as a masterless playerbot. This file holds the in-memory
 * list of enrolled characters (filled by the module, so playerbots builds and runs without it) and the extra
 * behaviour those characters get: full activity, paid class-trainer spells and automatic talents on level-up,
 * teleporting to a level-appropriate zone on level-up, and paid ammo restocking trips to a vendor.
 *
 * Released under the GNU GPL v2 license, like the rest of mod-playerbots.
 */

#ifndef _PLAYERBOT_TOFUAUTONOMOUSALT_H
#define _PLAYERBOT_TOFUAUTONOMOUSALT_H

#include "Define.h"
#include "ObjectGuid.h"

#include <functional>
#include <string>
#include <vector>

class Creature;
class Item;
class Player;
class PlayerbotAI;
class Quest;
class SpellInfo;
class Unit;
class WorldObject;
struct ItemTemplate;
struct VendorItemData;

namespace TofuAutonomousAlt
{
struct Settings
{
    bool teleportForLevel = true;      // move to a zone for the new level on level-up
    bool learnTrainerSpells = true;    // learn class-trainer spells on level-up, paying the trainer cost
    bool autoTalents = true;           // spend free talent points on level-up in the current tree
    bool restock = true;               // travel to a vendor and buy ammo when it runs low
    uint32 ammoThreshold = 200;        // a hunter with less ammo than this goes shopping
    float vendorSearchDistance = 3000.0f;  // only vendors on the same map within this many yards

    // Hardcore survival (only for alts the module marks Hardcore with SetHardcore).
    float hardcoreRestHealthPct = 80.0f;   // start no new fight below this health
    float hardcoreFleeHealthPct = 30.0f;   // run from a fight below this health
    uint32 hardcoreMaxLevelsAbove = 2;     // grind targets at most this many levels above (stock: 4)

    // Parties (only for alts the module puts in a party with SetPartyMember).
    uint32 partyEliteMinMembers = 3;       // group quests and elite mobs need this many members present
    float partyPresentRange = 100.0f;      // a member counts as present within this many yards, on the same map

    // Restock trips to the guild hub (the module decides when; these are the thresholds it asks about).
    float restockBagPct = 50.0f;           // bags this full (percent of slots) call for a trip
    float restockDurabilityPct = 25.0f;    // lowest equipped item durability below this calls for a trip

    // Multibox: a real player's own altbots in his group (mod-autonomous-altbots Multibox.*).
    bool multiboxEnable = false;
    bool multiboxTraining = true;          // pay for class spells at level-up and whisper when short of gold
    bool multiboxQuests = false;           // the module accepts, turns in, and abandons the player's quests for his alts
    uint32 multiboxAcceptFallbackMs = 0;   // after the player accepts, alts still without the quest get it this late (0 = off)

    // Strangers (mod-autonomous-altbots Whisper.* and Invite.AnyPlayer).
    bool whisperEnable = false; // answer whispers from people who may not control it with whisperMessage
    std::string whisperMessage; // the reply; empty = swallow the whisper without answering
    uint32 whisperCooldownMs = 10000; // at most one reply per bot and sender in this time
    bool inviteAnyPlayer = false; // accept a group invite from any real player, not only one who may control it
};

// The guild hub: a place with class and profession trainers, a forge and an anvil, and a vendor that buys and repairs.
// Written by the module. Errands only look for NPCs and objects within `radius` of the hub point.
struct HubSettings
{
    bool enable = false;
    uint32 mapId = 0;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float o = 0.0f;
    float radius = 120.0f;
    uint32 sellRepairEntry = 0;    // creature entry that buys and repairs (Kreemo)
    uint32 ammoVendorEntry = 0;    // npc_vendor list sold through sellRepairEntry for ammo (0 = its own list)
    uint32 errandStuckMs = 20000;  // a bot that has not reached an errand NPC after this long steps next to it
    uint32 reagentMin = 0;         // a class reagent the hub vendor sells, below this count, calls for a trip (0 = off)
};

// Restock needs, as bits (GetRestockNeeds).
enum RestockNeed : uint32
{
    RESTOCK_NONE = 0x00,
    RESTOCK_BAGS = 0x01,        // bags at or above restockBagPct
    RESTOCK_DURABILITY = 0x02,  // an equipped item below restockDurabilityPct
    RESTOCK_AMMO = 0x04,        // a hunter below the ammo threshold
    RESTOCK_TOOLS = 0x08,       // Self-Made: a profession tool is missing
    RESTOCK_STATION = 0x10,     // Self-Made: a craft that needs a forge or anvil is ready (mats in bags)
    RESTOCK_TRAINING = 0x20,    // a profession rank or class spell is waiting at a trainer and affordable
    RESTOCK_REAGENTS = 0x40     // a reagent of a known class spell, sold by the hub vendor, is below reagentMin
};

// Registry, written by mod-autonomous-altbots.
void SetEnabled(ObjectGuid::LowType guid, bool enabled);
void ReplaceAll(std::vector<ObjectGuid::LowType> const& guids);
bool IsEnabled(ObjectGuid::LowType guid);
void SetSettings(Settings const& settings);

// Items no bot ever sells, destroys, or deposits (item usage KEEP), such as the Pocket Portal; set by the module from
// AutonomousAltBots.KeepItems.
void SetKeptItems(std::vector<uint32> const& itemIds);
bool IsKeptItem(uint32 itemId);
Settings GetSettings();

// True when the player knows a higher rank of this spell. The core keeps every rank of a spell that stacks with its ranks (Rebirth, Gift of the Wild) active, so reagent checks use this to count only the highest known rank.
bool IsSupersededRank(Player* player, SpellInfo const* spellInfo);

// True when this character is enrolled and is currently running as a playerbot (not driven by a game client).
bool IsActive(Player* player);

// Hardcore flag, written by mod-autonomous-altbots while the character's Hardcore challenge is active.
void SetHardcore(ObjectGuid::LowType guid, bool hardcore);
// True when IsActive(player) and the character is flagged Hardcore.
bool IsHardcore(Player* player);

// Flee state for Hardcore alts: once a flee starts below the flee threshold it continues until health is back at the
// rest threshold or the fight is over. MarkFleeing is called each time the flee action runs.
void MarkFleeing(ObjectGuid::LowType guid);
bool IsFleeing(ObjectGuid::LowType guid);

// True when `from` may take control of this autonomous alt: a GM, a character on the same account, a member of the
// same guild (if Playerbots.AllowGuildBots), or a linked account (if Playerbots.AllowTrustedAccountBots).
bool CanControl(Player* bot, Player* from);

// Whisper hook (playerbots OnPlayerCanUseChat, before HandleCommand). True when this whisper is handled here and must not reach the bot's command handler: Settings::whisperEnable, the bot IsActive and in autonomous mode (no real player as master), and the sender is a real player (game client, not a bot or selfbot) who may not control it. The bot whispers Settings::whisperMessage back, at most once per Settings::whisperCooldownMs per sender.
bool HandleStrangerWhisper(Player* bot, Player* from);

// True when this autonomous alt may join a group the inviter leads: CanControl, or Settings::inviteAnyPlayer and the inviter is a real player. The inviter then becomes its master (an altbot until it leaves that group).
bool CanInvite(Player* bot, Player* inviter);

// Parties, written by mod-autonomous-altbots. A party id of 0 means none. The roster size counts every member,
// online or not.
void SetPartyMember(ObjectGuid::LowType guid, uint32 partyId);
void SetPartyRosterSize(uint32 partyId, uint32 size);
void ClearParties();
uint32 GetPartyId(ObjectGuid::LowType guid);
uint32 GetPartyRosterSize(uint32 partyId);

// True when IsActive(bot), the bot is in a party, and it leads its group.
bool IsPartyLeader(Player* bot);

// Members of the bot's group (the bot included) that are online, alive, on the same map, and within
// partyPresentRange of it. 1 when the bot has no group.
uint32 CountPresentGroupMembers(Player* bot);

// Quest rule for party members: -1 when the bot is not an autonomous alt in a party (use the stock rule), else 1 or 0.
// A normal quest needs its suggested group size present; a group (elite) quest needs at least partyEliteMinMembers.
// With forKeeping, the party roster counts too, so a party that is one member short keeps its quests.
int32 PartyQuestCapable(Player* bot, Quest const* quest, bool forKeeping);

// Elite rule for party members: -1 when not an autonomous alt in a party, else 1 when at least partyEliteMinMembers
// are present.
int32 PartyCanFightElite(Player* bot);

// Quest-giver relay: when a party leader talks to a quest giver, its present party members are told to walk to the
// same giver and accept and turn in there too (a bot leader sends no client packets for followers to copy).
void NotifyPartyQuestGiver(Player* leader, ObjectGuid giver);
bool GetPendingQuestGiver(ObjectGuid::LowType guid, ObjectGuid& giver);
void ClearPendingQuestGiver(ObjectGuid::LowType guid);

// Learns every class-trainer spell the character can learn now and can pay for, cheapest first within each required
// level, deducting the trainer cost. Never teaches profession recipes, riding, or weapon skills. Returns the count.
// `shortfall`, when given, receives the gold (copper) the character was missing for the spells it could not afford.
uint32 LearnClassTrainerSpells(Player* bot, uint32* shortfall = nullptr);

// Multibox: a playerbot (not a random bot) whose master is a real player in the same group, with Multibox on.
bool IsMultiboxAlt(Player* bot);

// Multibox quests: true for a multibox alt while the module owns its quests (Multibox.Quests). The stock quest actions
// then ignore the master's quest-giver packets (opening a giver, completing, accepting), so the module's turn-in at the
// master's reward and its accept fallback are the only automatic ways such a bot takes or turns in a quest. Shares and
// whisper commands still work.
bool LeavesQuestsToMultibox(Player* bot);

// True for the same bots while multibox training is on: the stock trainer action then ignores its master merely talking to
// a trainer (multibox trains class spells when he opens his class trainer's window; everything else is trained on command).
bool LeavesTrainingToMultibox(Player* bot);

// Group flights: mod-tofubots-adjustments sets this while its Flights.Enable is on. LeavesFlightsToTofuBots is then true
// for a player's own bot (not a random bot or selfbot, its master a real player), and the stock taxi action does nothing
// for it.
void SetGroupFlights(bool enabled);
bool LeavesFlightsToTofuBots(Player* bot);

// Summon limit: mod-tofubots-adjustments sets the check (a Wayfarer bot only comes from a few yards away, an Exiled one
// not onto GM Island) and reports a refusal itself. Asked by the stock summon action and by the summon that follows a
// group invite; a meeting stone is not limited. True without a check.
using SummonCheck = bool (*)(Player* summoner, Player* bot);
void SetSummonCheck(SummonCheck check);
bool MaySummon(Player* summoner, Player* bot);

// The bots the module's multibox steps act on for this player: every playerbot in his party or raid, in world, whose
// master he is and that passes IsMultiboxAlt. The quest tally of mod-tofubots-adjustments counts the same set.
std::vector<Player*> MultiboxAltsOf(Player* main);

// Multibox.AcceptFallbackSeconds in milliseconds, 0 when the accept fallback is off or Multibox.Quests is off.
uint32 MultiboxAcceptFallbackMs();

// Bot services: mod-autonomous-altbots registers its multibox vendor sale and guild bank deposit for one bot, so other
// modules (mod-tofubots-adjustments fishing) apply the same rules. With no handler set, both return false and do
// nothing. Sell: at this vendor (the bot must be able to interact with it), sells what the multibox vendor step sells
// (no repair, no restock); `sold` counts the items, `money` the copper gained. Map thread of the bot.
using SellJunkHandler = std::function<bool(Player* bot, Creature* vendor, uint32& sold, uint32& money)>;
// Deposit: into the bot's own guild's bank (the bot must be able to interact with `bank`, a guild bank object), what
// the multibox guild bank step deposits, into the same tabs, then its gold step; `deposited` and `failed` count items.
// The bot says its own problems (no guild, tabs full). World thread only (guild bank changes are world-thread work).
using GuildBankDepositHandler = std::function<bool(Player* bot, WorldObject* bank, uint32& deposited, uint32& failed)>;
void SetBotServices(SellJunkHandler sell, GuildBankDepositHandler deposit);
bool SellJunk(Player* bot, Creature* vendor, uint32& sold, uint32& money);
bool DepositToGuildBank(Player* bot, WorldObject* bank, uint32& deposited, uint32& failed);

// Held items: another module (mod-tofubots-adjustments fishing) registers a test for items a bot must keep in its bags
// for now, such as the weapons it put away to hold a fishing pole. The multibox sale and guild bank deposit (both
// through the handlers above and when the player opens a vendor or guild bank) skip every item it returns true for.
// With no test set, IsHeldItem returns false. Called on the thread that runs the sale or deposit.
using HeldItemCheck = std::function<bool(Player* bot, Item* item)>;
void SetHeldItemCheck(HeldItemCheck check);
bool IsHeldItem(Player* bot, Item* item);

// Repair and restock for one bot at a vendor, registered by mod-autonomous-altbots like the services above.
// RepairAndRestock: what the multibox vendor step does after the sale (repairs at a vendor that repairs, buys ammo and
// class reagents from its list), for the bot's gold; false when the bot cannot interact with it. Map thread of the bot.
// NeedsRestock: whether that would buy anything from this vendor list; with no list, whether the bot is short of ammo
// or a class reagent at all. With no handler set, both return false.
struct RestockResult
{
    uint32 repairCost = 0;  // copper
    uint32 restockCost = 0;
    std::vector<uint32> bought;  // item ids
    bool stillBroken = false;    // not enough gold to repair everything
    bool shortOfGold = false;    // not enough gold to restock
};
using RestockHandler = std::function<bool(Player* bot, Creature* vendor, RestockResult& result)>;
using RestockCheck = std::function<bool(Player* bot, VendorItemData const* items)>;
void SetRestockService(RestockHandler restock, RestockCheck needs);
bool RepairAndRestock(Player* bot, Creature* vendor, RestockResult& result);
bool NeedsRestock(Player* bot, VendorItemData const* items);

// Automatic behaviors a player can turn off per bot (mod-tofubots-adjustments, TofuBot's Manage Auto-Behaviors window).
// Off stops only what happens by itself: the bot's commands still do it. With no check set, all are on.
enum class AutoBehavior : uint8
{
    GuildBank,    // deposit items and gold when the player opens the guild bank
    Vendor,       // sell junk, repair, and restock when he opens a vendor
    Hearthstone,  // set the hearthstone where he sets his
    Spells,       // learn class spells at level-up and when he opens a class trainer
    Talents,      // spend talent points at level-up
    Equip,        // put on better gear it receives
    Count
};
using AutoBehaviorCheck = std::function<bool(Player* bot, AutoBehavior behavior)>;
void SetAutoBehaviorCheck(AutoBehaviorCheck check);
bool IsAutoBehaviorOn(Player* bot, AutoBehavior behavior);

// Bots told to stay on the ground beside a flying master (mod-tofubots-adjustments, the mount setting): the movement
// step then never puts a bot on a flying mount in the air. With no check set, false. Map thread of the bot.
using GroundedCheck = std::function<bool(Player* bot)>;
void SetGroundedCheck(GroundedCheck check);
bool StaysGrounded(Player* bot);

// Items given to a bot by code (not bought through a vendor packet): stores count of itemId the way a vendor purchase
// does (CanStoreNewItem with NULL_BAG, then StoreNewItem), so existing stacks in any bag (quivers and ammo pouches
// included) are filled first, then free slots in any bag. Returns the stored item, or nullptr when it does not fit.
// Player::StoreNewItemInBestSlots, used before, tries to equip the item and then stores it in the backpack only.
Item* StoreStacked(Player* bot, uint32 itemId, uint32 count);

// An item in the bot's backpack or bags that starts the quest (item_template.startquest), or nullptr. A quest
// accepted from that item (AddQuestAndCheckCompletion with the item as giver) runs the item's accept script and
// destroys the item unless the quest needs it to be turned in, as when a player accepts from his own item.
Item* FindQuestStarterItem(Player* bot, uint32 questId);

// A player's own bot (not a random bot) whose master is a real player in the same group. Such bots never drop quests
// on their own (clean quest log, new rpg log organizing); they abandon only when the player abandons.
bool IsAltWithRealPlayer(Player* bot);

// Called at the start of NewRpgStatusUpdateAction. Starts, advances, or ends an ammo restocking trip. Returns true
// when it changed the bot's rpg status this tick.
bool UpdateRestock(PlayerbotAI* botAI);

// Forget per-character trip state (on logout or when the character is disabled).
void ClearBotState(ObjectGuid::LowType guid);

// ---- Self-Made (TofuSelfCrafted.cpp) ----

// Written by the module while the character's Self-Made challenge is active: the primary profession skill ids it
// learns into free slots, in order. An empty list turns Self-Made handling off for the character.
void SetSelfCrafted(ObjectGuid::LowType guid, std::vector<uint32> const& professionSkills);
std::vector<uint32> GetSelfCraftedProfessions(ObjectGuid::LowType guid);
// True when IsActive(bot) and the character has a Self-Made profession list.
bool IsSelfCrafted(Player* bot);
void ClearSelfCraftedState(ObjectGuid::LowType guid);

// Learns, paying the trainer cost: the listed professions into free primary slots, then every rank and recipe the
// trainers teach for the primary professions the character knows. With `trainerNpc`, only that NPC's trainer list
// (a hub errand); without, any trainer in the world. Also buys vendor recipes it can learn when `vendorNpc` is given.
uint32 LearnProfessions(Player* bot, Creature* trainerNpc = nullptr, uint32* shortfall = nullptr);
uint32 BuyVendorRecipes(Player* bot, Creature* vendorNpc);

// Buys missing profession tools and the vendor-sold reagents the current craft goal needs from this NPC's list.
uint32 BuyCraftSupplies(Player* bot, Creature* vendorNpc);

// One crafting step for a Self-Made alt: refresh the craft goal, then disenchant, prospect, or craft one item that
// the goal needs. With `atStation`, crafts that need a nearby forge or anvil are allowed when one is in reach.
// Returns true when it cast something this tick.
bool UpdateCrafting(PlayerbotAI* botAI, bool atStation);

// True when a craft that needs a station (forge, anvil) has all its reagents in the bags.
bool HasPendingStationCraft(Player* bot);
// The spell focus ids (SpellFocusObject.dbc) the bot's known recipes need, each once: the focus of single-ore
// smelting recipes first, so bars are made before the crafts that use them.
std::vector<uint32> StationFocuses(Player* bot);
// The primary profession a tradeskill trainer NPC teaches (0 = not a profession trainer).
uint32 TrainerProfessionSkill(Creature* creature);
// True when a known primary profession is at its skill cap and a trainer would teach the next rank now.
bool HasTrainableProfessionRank(Player* bot);
// True when a hunter is below the ammo threshold.
bool NeedsAmmoRestock(Player* bot);
// ITEM_SUBCLASS_ARROW or ITEM_SUBCLASS_BULLET for the ranged weapon equipped, 0 for none.
uint32 AmmoSubClassFor(Player* bot);
// True when a gathering or craft spell the character knows needs a tool it does not carry.
bool IsMissingTool(Player* bot);

// The goal as text for `.autoalt status`: professions, skill, and what it is working toward.
std::string DescribeSelfCrafted(Player* bot);

// Grind steering: below 1.0 makes the creature look nearer to GrindTargetValue (skinnable beasts when the goal needs
// leather, humanoids when it needs cloth). 1.0 for everyone else.
float GrindPreferenceFactor(Player* bot, Unit* unit);
// The same in two steps, for a loop over many candidates: the goal's needs once (0 for a bot that is not Self
// Crafted or whose goal needs no leather or cloth; this is the only step that takes a lock), then the factor per
// candidate.
uint32 GrindPreferenceNeeds(Player* bot);
float GrindPreferenceFactor(Player* bot, Unit* unit, uint32 needs);
// New rpg steering: the status the goal wants from idle (RPG_DO_GATHER for ore, RPG_GO_GRIND for leather or cloth),
// or -1 for no preference.
int32 PreferredRpgStatus(PlayerbotAI* botAI);

// Item usage for Self-Made: equipment the character can never wear because it did not craft it. Enchanters
// disenchant it (DISENCHANT); everyone else sells it.
bool IsUnwearableForSelfCrafted(Player* bot, ItemTemplate const* proto);
bool CanDisenchantForSelfCrafted(Player* bot, ItemTemplate const* proto);
// True while ItemUsageValue should judge an item as if this character had crafted it (set by the craft goal search,
// or when the character carries a copy it crafted itself).
bool AssumeCraftedByBot(Player* bot, uint32 itemId);

// ---- Restock and the guild hub (TofuHub.cpp) ----

void SetHubSettings(HubSettings const& settings);
HubSettings GetHubSettings();

// What a trip to the hub would fix now (RestockNeed bits). World thread.
uint32 GetRestockNeeds(Player* bot);

// True when the hub sells ammo (HubSettings enable and ammoVendorEntry): autonomous alts then restock ammo only at the
// hub, never on a walk to a world ammo vendor (UpdateRestock).
bool HubSellsAmmo();

// Hub visit state per character, written by the module: active from the teleport in until the teleport back.
void SetHubVisit(ObjectGuid::LowType guid, bool active);
bool IsHubVisitActive(ObjectGuid::LowType guid);
bool IsHubVisitDone(ObjectGuid::LowType guid);

// One step of the errand list while a hub visit is active: walk to the vendor (sell, repair, ammo), the class
// trainer, each profession trainer (ranks, recipes, tools, reagents), and the forge and anvil (station crafts).
// Marks the visit done after the last errand. Returns true when it moved or acted.
// `moveTo` walks the bot toward an object (the action's MovementAction::MoveTo); it returns false when it cannot.
bool UpdateHubErrands(PlayerbotAI* botAI, std::function<bool(WorldObject*)> const& moveTo);

// ---- Dungeons (Phase 2) ----

// Dungeon Finder role override for party members (PLAYER_ROLE_* bits; 0 = playerbots' own choice).
void SetLfgRoles(ObjectGuid::LowType guid, uint8 roles);
uint8 GetLfgRoles(ObjectGuid::LowType guid);

// Set by the module while a party is queued or inside its dungeon: members accept the proposal, keep their group,
// and decline outside invites.
void SetDungeonBusy(ObjectGuid::LowType guid, bool busy);
bool IsDungeonBusy(ObjectGuid::LowType guid);

// True when IsActive(player) and it is in a party (dungeon-clear checks this before taking its commands).
bool IsTofuPartyBot(Player* player);

// Dungeon clear requests: the module asks for a run when its party is queued; mod-dungeon-clear (Tofu fork) starts the
// clear once the whole group is inside and reports when the run ends.
struct DungeonClearRequest
{
    ObjectGuid leader;       // the party's group leader
    bool hardcore = false;   // no post-combat resurrection
    bool started = false;
    uint32 since = 0;        // getMSTime() of the request
};

void RequestDungeonClear(ObjectGuid leader, bool hardcore);
void CancelDungeonClear(ObjectGuid leader);
std::vector<DungeonClearRequest> GetDungeonClearRequests();
void MarkDungeonClearStarted(ObjectGuid leader);
// Called by mod-dungeon-clear when a run on `tank`'s group ends (map thread).
void ReportDungeonClearEnded(Player* tank, bool allCleared);
// The module reads the result once per group.
bool ConsumeDungeonClearResult(ObjectGuid::LowType groupLow, bool& allCleared);

// ---- Gankers (TofuGank.cpp) ----

// A ganker hunts PvP-flagged enemy players while hunting. Three tiers: a random bot in the map ganker guild (Clanker
// Gankers) hunts one victim in its own zone and rides to it; a random bot in the assassin guild (The Dark Brotherhood)
// teleports to a flight master near its victim, on any map, and rides from there; an autonomous alt with the gank role hunts like an assassin and keeps its own guild. Guild
// membership is the random-bot roster. Written by the module (AutonomousAltBots.Gank.*).
struct GankSettings
{
    bool enable = false;
    uint32 maxLevelsBelow = 15;          // a normal victim is 0 to this many levels below the ganker
    uint32 hardcoreMaxLevelsAbove = 3;   // a Hardcore victim: the ganker at most this many levels above it
    uint32 hardcoreMaxLevelsBelow = 2;   // and at most this many levels below it
    uint32 victimCooldownMs = 600000;    // no ganker targets a victim this long after a ganker killed it
    float huntRange = 300.0f;            // an alt looks for victims within this many yards
    float fleeHealthPct = 30.0f;         // below this, with two or more enemy players on it, the ganker runs
    uint32 mapGankerGuildId = 0;  // the map ganker guild (0: none)
    uint32 assassinGuildId = 0;  // the assassin guild (0: none)
    uint32 assassinHardcoreWindow = 1;  // an assassin attacks a Hardcore victim at most this many levels apart
    uint32 assassinMaxPerVictim = 1;  // assassins hunting one victim at a time
    bool assassinTargetAltbots = true;  // gankers of every tier hunt players' and autonomous altbots too
    bool assassinTargetRandomBots = true;  // gankers of every tier hunt random and addclass bots too
};

enum class GankTier : uint8
{
    NONE = 0,
    ALT,  // autonomous alt with the gank role
    MAP,  // random bot in the map ganker guild
    ASSASSIN,  // random bot in the assassin guild
    ELITE  // member of an aggressive elite unit (TofuElites); the unit hunts as one, and playerbots runs the hunt itself
};

void SetGankSettings(GankSettings const& settings);
GankSettings GetGankSettings();

// Role and hunt state, written by the module (world thread).
void SetGanker(ObjectGuid::LowType guid, bool ganker);
void SetHunting(ObjectGuid::LowType guid, bool hunting);
// The bot's tier: ALT when gankers are on, IsActive(bot), and the character has the gank role; MAP or ASSASSIN when
// gankers are on and a random bot is in that guild; else NONE.
GankTier GetGankTier(Player* bot);
// True when GetGankTier(bot) is not NONE.
bool IsGanker(Player* bot);
// True when IsGanker(bot) and the module has it on a hunt (not falling back to its normal play).
bool IsHunting(Player* bot);
// One of the two ganker guilds (whether gankers are on or not): playerbots never assigns other bots to them, and their
// members prefer very large guilds, so they never leave one for its size.
bool IsGankGuild(uint32 guildId);

// A map ganker or assassin hunts only the victim it has claimed. One victim has at most one map ganker and
// assassinMaxPerVictim assassins at a time; alts claim nothing. The module claims and releases (world thread); reads and
// SetGankRideStuck are safe on any thread.
struct GankClaim
{
    ObjectGuid victim;  // empty: none
    GankTier tier = GankTier::NONE;
    uint32 zoneId = 0;  // the only zone a map ganker hunts the victim in; 0 for an assassin
    bool stuck = false;  // the ride there makes no progress
};

// False when the victim is taken; always true for an alt.
bool ClaimGankTarget(Player* ganker, Player* victim);
void ReleaseGankTarget(ObjectGuid::LowType ganker);
bool IsGankTargetTaken(Player* ganker, Player* victim);
GankClaim GetGankClaim(ObjectGuid::LowType ganker);
void SetGankRideStuck(ObjectGuid::LowType ganker, bool stuck);

// Characters in the world whose Hardcore challenge is active (every character but random and addclass bots), replaced
// by the module at each check while a ganker is out.
void ReplaceHardcorePlayers(std::vector<ObjectGuid::LowType> const& guids);
bool IsHardcorePlayer(ObjectGuid::LowType guid);

// Kill cooldown, shared by every ganker. RecordGankKill runs on map threads (OnPlayerPVPKill).
void RecordGankKill(ObjectGuid::LowType victim);
bool IsOnGankCooldown(ObjectGuid::LowType victim);

// The lasting part of the victim rule: whom the ganker may hunt at all, wherever that character is and whether it is
// flagged or not. Hardcore victims must be real players (a game client, a selfbot included); a Hardcore bot is never a
// victim. An assassin's Hardcore victim is at most assassinHardcoreWindow levels apart; other tiers use the
// hardcoreMaxLevels window. A random ganker with a temperament goes by TofuTemperament::IsPrey instead of the level
// windows; the level cap of TofuTemperament holds for every ganker.
bool IsGankPrey(Player* ganker, Player* victim);

// The character is where a ganker can ride to: in the open world, not on a flight, in no capital or sanctuary.
bool CanReachGankVictim(Player* victim);

// The whole victim rule: prey, reachable, alive, flagged, and off cooldown. With `sameMapOnly`, the ganker can also
// attack it from here on: same map, and the claimed victim (for a map ganker, in the zone of the claim) or within
// huntRange.
bool IsGankVictim(Player* ganker, Player* victim, bool sameMapOnly);

// The victim is in the zone the map ganker is in.
bool IsInGankZone(Player* ganker, Player* victim);

// World thread: whether any character is a victim the random ganker could claim now: in its zone for a map ganker,
// anywhere for an assassin.
bool HasGankVictim(Player* ganker);

// The best victim within huntRange of an alt: real players before bots, then the nearest. Map thread.
Player* FindGankVictim(Player* ganker);
}  // namespace TofuAutonomousAlt

#endif
