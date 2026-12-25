-- Tofu Worldview: twins in the fixed random-bot population
--
-- What it changes: adds two columns to playerbots_tofu_population (src/Bot/TofuPopulation.cpp): slot (the bot's number among the bots of its faction, role, and bracket; the bot of the other faction with the same role, bracket, and slot is its twin; 65535 = none yet) and run (how often the bot started over in this place; 0 = not yet). The server fills them at its next start.
-- Schema: acore_playerbots. Applied by the worldserver's playerbots updater at the next start (state CUSTOM), after tofu_2026_12_22_02_tofu_population.sql.
-- Re-runnable: adds a column only when it is missing.
-- Check: SELECT COUNT(*) FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = 'acore_playerbots' AND TABLE_NAME = 'playerbots_tofu_population' AND COLUMN_NAME IN ('slot', 'run'); expected 2
-- Revert: only with a playerbots build that does not read the columns: ALTER TABLE `playerbots_tofu_population` DROP COLUMN `slot`, DROP COLUMN `run`;

SET @tofu_sql = (SELECT IF(COUNT(*) = 0, 'ALTER TABLE `playerbots_tofu_population` ADD COLUMN `slot` smallint unsigned NOT NULL DEFAULT 65535 AFTER `gear_tier`', 'DO 0') FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'playerbots_tofu_population' AND COLUMN_NAME = 'slot');
PREPARE tofu_stmt FROM @tofu_sql;
EXECUTE tofu_stmt;
DEALLOCATE PREPARE tofu_stmt;

SET @tofu_sql = (SELECT IF(COUNT(*) = 0, 'ALTER TABLE `playerbots_tofu_population` ADD COLUMN `run` int unsigned NOT NULL DEFAULT 0 AFTER `slot`', 'DO 0') FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'playerbots_tofu_population' AND COLUMN_NAME = 'run');
PREPARE tofu_stmt FROM @tofu_sql;
EXECUTE tofu_stmt;
DEALLOCATE PREPARE tofu_stmt;
