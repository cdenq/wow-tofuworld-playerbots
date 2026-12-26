-- Tofu Worldview: the gear tier of the elites
--
-- What it changes: adds two columns to playerbots_tofu_elites (tofu_2026_12_25_01_tofu_elites.sql, src/Bot/TofuElites.cpp): gear_tier (6 to 9, rolled once; 0 = not rolled yet) and gear_done (1 = the bot already wears gear of its tier). The server rolls the tiers at its next start and gears each elite once, at its first login after that.
-- Schema: acore_playerbots. Applied by the worldserver's playerbots updater at the next start (state CUSTOM).
-- Re-runnable: does nothing when the columns exist.
-- Check: SELECT COUNT(*) FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = 'acore_playerbots' AND TABLE_NAME = 'playerbots_tofu_elites' AND COLUMN_NAME IN ('gear_tier', 'gear_done'); expected 2
-- Revert: only with a playerbots build that does not read the columns: ALTER TABLE `playerbots_tofu_elites` DROP COLUMN `gear_tier`, DROP COLUMN `gear_done`;

SET @tofu_sql := IF((SELECT COUNT(*) FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'playerbots_tofu_elites' AND COLUMN_NAME = 'gear_tier') = 0, 'ALTER TABLE `playerbots_tofu_elites` ADD COLUMN `gear_tier` tinyint unsigned NOT NULL DEFAULT 0, ADD COLUMN `gear_done` tinyint unsigned NOT NULL DEFAULT 0', 'DO 0');
PREPARE tofu_stmt FROM @tofu_sql;
EXECUTE tofu_stmt;
DEALLOCATE PREPARE tofu_stmt;
