-- Tofu Worldview: the fixed random-bot population
--
-- What it changes: adds playerbots_tofu_population, one row per random-bot character (src/Bot/TofuPopulation.cpp): its role (0 normal, 1 ganker, 2 assassin, 3 roleplayer, 4 elite, 5 adventurer), its level bracket (80 and 80 for the permanent level 80 share), its gear tier, when its current run of the bracket started (unix time), and the seconds it has played at level 80 in the top leveling bracket. The server fills it at its first start with Playerbots.TofuPopulation.Enable = 1.
-- Schema: acore_playerbots. Applied by the worldserver's playerbots updater at the next start (state CUSTOM).
-- Re-runnable: does nothing when the table exists, so the roles are kept.
-- Check: SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = 'acore_playerbots' AND TABLE_NAME = 'playerbots_tofu_population'; expected 1
-- Revert: set Playerbots.TofuPopulation.Enable = 0 first, then DROP TABLE `playerbots_tofu_population`; every bot then loses its stored role and bracket.

CREATE TABLE IF NOT EXISTS `playerbots_tofu_population` (
  `guid` int unsigned NOT NULL,
  `role` tinyint unsigned NOT NULL,
  `bracket_low` tinyint unsigned NOT NULL,
  `bracket_high` tinyint unsigned NOT NULL,
  `gear_tier` tinyint unsigned NOT NULL,
  `run_start` int unsigned NOT NULL DEFAULT 0,
  `top_played` int unsigned NOT NULL DEFAULT 0,
  PRIMARY KEY (`guid`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;
