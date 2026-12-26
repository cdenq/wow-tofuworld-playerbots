-- Tofu Worldview: the stakes of death rolls in progress
--
-- What it changes: adds the table playerbots_tofu_seek_stake (src/Bot/TofuSeek.cpp): the gold in copper a character has put up for a death roll with a visiting bot. A row lives only while the game runs; a row left over from a crash or shutdown is mailed back to the character at the next start, then deleted.
-- Schema: acore_playerbots. Applied by the worldserver's playerbots updater at the next start (state CUSTOM).
-- Re-runnable: does nothing when the table exists.
-- Check: SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = 'acore_playerbots' AND TABLE_NAME = 'playerbots_tofu_seek_stake'; expected 1
-- Revert: set Playerbots.TofuSeek.Enable = 0 first, then DROP TABLE `playerbots_tofu_seek_stake`;

CREATE TABLE IF NOT EXISTS `playerbots_tofu_seek_stake` (
  `guid` int unsigned NOT NULL,
  `stake` int unsigned NOT NULL,
  PRIMARY KEY (`guid`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;
