-- Tofu Worldview: the units and fixed traits of the elites
--
-- What it changes: adds the table playerbots_tofu_elites (src/Bot/TofuElites.cpp): one row per elite with its unit (elites with the same number play as a party), its job (0 any, 1 healer, 2 melee, 3 ranged), whether it already started over in the spec of that job, and the traits of its unit: aggressive (1 = starts fights with its exact level), tenacity (0 stubborn, 1 steady, 2 flighty), and appetite. The server fills it at its next start.
-- Schema: acore_playerbots. Applied by the worldserver's playerbots updater at the next start (state CUSTOM).
-- Re-runnable: does nothing when the table exists.
-- Check: SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = 'acore_playerbots' AND TABLE_NAME = 'playerbots_tofu_elites'; expected 1
-- Revert: only with a playerbots build that does not read the table: DROP TABLE `playerbots_tofu_elites`;

CREATE TABLE IF NOT EXISTS `playerbots_tofu_elites` (
  `guid` int unsigned NOT NULL,
  `unit` int unsigned NOT NULL,
  `job` tinyint unsigned NOT NULL DEFAULT 0,
  `spec_done` tinyint unsigned NOT NULL DEFAULT 0,
  `aggressive` tinyint unsigned NOT NULL DEFAULT 0,
  `tenacity` tinyint unsigned NOT NULL DEFAULT 1,
  `appetite` tinyint unsigned NOT NULL DEFAULT 2,
  PRIMARY KEY (`guid`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;
