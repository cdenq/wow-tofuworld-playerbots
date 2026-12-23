/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "AutoMaintenanceOnLevelupAction.h"
#include "BroadcastHelper.h"
#include "ChatHelper.h"
#include "PlayerbotAIConfig.h"
#include "PlayerbotFactory.h"
#include "RandomPlayerbotMgr.h"
#include "SharedDefines.h"
#include "SpellMgr.h"
#include "TofuAutonomousAlt.h"

bool AutoMaintenanceOnLevelupAction::Execute(Event /*event*/)
{
    AutoPickTalents();
    AutoLearnSpell();
    AutoTeleportForLevel();
    AutoUpgradeEquip();

    return true;
}

void AutoMaintenanceOnLevelupAction::AutoTeleportForLevel()
{
    // Tofu: autonomous alts also move to a zone for their new level (never to a city, which would move the hearth).
    // Hardcore alts never teleport: a new zone at the new level is where they would die.
    bool const autonomousAlt = TofuAutonomousAlt::IsActive(bot) && TofuAutonomousAlt::GetSettings().teleportForLevel &&
                               !TofuAutonomousAlt::IsHardcore(bot);

    if (!sPlayerbotAIConfig.AutoTeleportForLevel || (!sRandomPlayerbotMgr.IsRandomBot(bot) && !autonomousAlt))
        return;

    if (botAI->HasGameClientMaster())
        return;

    if (autonomousAlt)
    {
        // Tofu: never out of an instance, a queued or running dungeon, a hub visit, or a group. A party is moved by
        // the altbots module, and teleporting its leader out of a dungeon would end the run.
        ObjectGuid::LowType const guid = bot->GetGUID().GetCounter();
        if (bot->GetMap()->Instanceable() || TofuAutonomousAlt::IsDungeonBusy(guid) ||
            TofuAutonomousAlt::IsHubVisitActive(guid) || bot->GetGroup())
            return;

        sRandomPlayerbotMgr.TofuTeleportForLevel(bot);
    }
    else
        sRandomPlayerbotMgr.RandomTeleportForLevel(bot);
    return;
}

void AutoMaintenanceOnLevelupAction::AutoPickTalents()
{
    bool const isRandomBot = sRandomPlayerbotMgr.IsRandomBot(bot);
    // Tofu: autonomous alts spend new points in their current tree (reset stays false for them below).
    bool const autonomousAlt = TofuAutonomousAlt::IsActive(bot) && TofuAutonomousAlt::GetSettings().autoTalents;
    if (!(isRandomBot ? sPlayerbotAIConfig.AutoPickTalents
                      : (autonomousAlt || sPlayerbotAIConfig.AutoPickTalentsForPlayerControlledBots)))
        return;

    if (bot->GetFreeTalentPoints() <= 0)
        return;

    if (!TofuAutonomousAlt::IsAutoBehaviorOn(bot, TofuAutonomousAlt::AutoBehavior::Talents))
        return;

    PlayerbotFactory factory(bot, bot->GetLevel());
    factory.InitTalentsTree(true, true, isRandomBot);
    factory.InitPetTalents();
}

void AutoMaintenanceOnLevelupAction::AutoLearnSpell()
{
    std::ostringstream out;
    LearnSpells(&out);

    if (!out.str().empty())
    {
        std::string const temp = out.str();
        out.seekp(0);
        out << "Learned spells: ";
        out << temp;
        out.seekp(-2, out.cur);
        out << ".";
        botAI->TellMaster(out);
    }
    return;
}

void AutoMaintenanceOnLevelupAction::LearnSpells(std::ostringstream* out)
{
    BroadcastHelper::BroadcastLevelup(botAI, bot);
    if (!TofuAutonomousAlt::IsAutoBehaviorOn(bot, TofuAutonomousAlt::AutoBehavior::Spells))
        return;

    // Tofu: autonomous alts pay for class-trainer spells only (no free professions, riding, weapon skills, or pet).
    bool const autonomousAlt =
        TofuAutonomousAlt::IsActive(bot) && TofuAutonomousAlt::GetSettings().learnTrainerSpells;

    if (sPlayerbotAIConfig.AutoLearnTrainerSpells && sRandomPlayerbotMgr.IsRandomBot(bot))
        LearnTrainerSpells(out);
    else if (autonomousAlt)
    {
        TofuAutonomousAlt::LearnClassTrainerSpells(bot);
        // Self Crafted alts also learn their professions, ranks, and trainer recipes, paying the trainer cost; not while
        // grouped with their player, who trains professions by command.
        if (TofuAutonomousAlt::IsSelfCrafted(bot) && !TofuAutonomousAlt::IsMultiboxAlt(bot))
            TofuAutonomousAlt::LearnProfessions(bot);
    }
    else if (TofuAutonomousAlt::IsMultiboxAlt(bot) && TofuAutonomousAlt::GetSettings().multiboxTraining)
    {
        // Tofu multibox: a player's own altbot in his group pays for its class spells and says when it is short.
        uint32 shortfall = 0;
        TofuAutonomousAlt::LearnClassTrainerSpells(bot, &shortfall);
        if (shortfall)
            botAI->TellMaster("I need " + ChatHelper::formatMoney(shortfall) + " more to train my new spells.");
    }

    // Tofu: quest spells for every autonomous alt, also when its class spells wait for the hub trainer
    // (AutonomousAltBots.LevelUp.LearnTrainerSpells = 0).
    if (sPlayerbotAIConfig.AutoLearnQuestSpells &&
        (sRandomPlayerbotMgr.IsRandomBot(bot) || TofuAutonomousAlt::IsActive(bot)))
        LearnQuestSpells(out);
}

void AutoMaintenanceOnLevelupAction::LearnTrainerSpells(std::ostringstream* /*out*/)
{
    PlayerbotFactory factory(bot, bot->GetLevel());
    factory.InitSkills();
    factory.InitClassSpells();
    factory.InitAvailableSpells();
    factory.InitPet();
}

void AutoMaintenanceOnLevelupAction::LearnQuestSpells(std::ostringstream* out)
{
    ObjectMgr::QuestMap const& questTemplates = sObjectMgr->GetQuestTemplates();
    for (ObjectMgr::QuestMap::const_iterator i = questTemplates.begin(); i != questTemplates.end(); ++i)
    {
        Quest const* quest = i->second;

        if (!quest->GetRequiredClasses() || quest->IsRepeatable() || quest->GetMinLevel() < 10 ||
            quest->GetMinLevel() > bot->GetLevel())
        {
            continue;
        }

        if (!bot->SatisfyQuestClass(quest, false) || !bot->SatisfyQuestRace(quest, false) ||
            !bot->SatisfyQuestSkill(quest, false))
        {
            continue;
        }

        int32 spellId = quest->GetRewSpellCast();
        if (!spellId)
            continue;

        SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellId);
        if (!spellInfo)
            continue;

        bool found = false;
        for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        {
            if (spellInfo->Effects[i].Effect == SPELL_EFFECT_LEARN_SPELL && spellInfo->Effects[i].TriggerSpell &&
                !bot->HasSpell(spellInfo->Effects[i].TriggerSpell))
            {
                if (SpellInfo const* triggeredInfo = sSpellMgr->GetSpellInfo(spellInfo->Effects[i].TriggerSpell))
                    if (triggeredInfo->Effects[0].Effect == SPELL_EFFECT_TRADE_SKILL)
                        break;

                found = true;
                break;
            }
        }

        if (!found)
            continue;

        bot->CastSpell(bot, spellId, true);

        uint32 rewSpellId = quest->GetRewSpell();
        if (rewSpellId)
        {
            if (SpellInfo const* rewSpellInfo = sSpellMgr->GetSpellInfo(rewSpellId))
            {
                *out << FormatSpell(rewSpellInfo) << ", ";
                continue;
            }
        }

        *out << FormatSpell(spellInfo) << ", ";
    }
}

std::string const AutoMaintenanceOnLevelupAction::FormatSpell(SpellInfo const* sInfo)
{
    std::ostringstream out;
    std::string const rank = sInfo->Rank[0];

    if (rank.empty())
        out << "|cffffffff|Hspell:" << sInfo->Id << "|h[" << sInfo->SpellName[LOCALE_enUS] << "]|h|r";
    else
        out << "|cffffffff|Hspell:" << sInfo->Id << "|h[" << sInfo->SpellName[LOCALE_enUS] << " " << rank << "]|h|r";

    return out.str();
}

void AutoMaintenanceOnLevelupAction::AutoUpgradeEquip()
{
    if (!sRandomPlayerbotMgr.IsRandomBot(bot))
        return;

    PlayerbotFactory factory(bot, bot->GetLevel());

    factory.CleanupConsumables();

    factory.InitAmmo();
    factory.InitReagents();
    factory.InitFood();
    factory.InitConsumables();
    factory.InitPotions();

    if (sPlayerbotAIConfig.AutoUpgradeEquip)
        factory.InitEquipment(true);
}
