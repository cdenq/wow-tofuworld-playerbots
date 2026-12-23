-- Tofu Worldview: room for long strategy lists in playerbots_db_store
--
-- What it changes: column value of playerbots_db_store from varchar(255) to text. PlayerbotRepository::Save writes each bot's co, nc, and dead strategy lists there in one transaction; with the "tofu ..." strategies a list passes 255 characters, MySQL refuses the row (error 1406), and the whole save rolls back.
-- Schema: acore_playerbots. Applied by the worldserver's playerbots updater at the next start (state CUSTOM).
-- Re-runnable: MODIFY to the same type changes nothing.
-- Check: SELECT DATA_TYPE FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = 'acore_playerbots' AND TABLE_NAME = 'playerbots_db_store' AND COLUMN_NAME = 'value'; expected text
-- Revert: ALTER TABLE `playerbots_db_store` MODIFY `value` varchar(255) DEFAULT NULL; fails while a longer value is stored, so delete those bots' rows first.

ALTER TABLE `playerbots_db_store` MODIFY `value` text DEFAULT NULL;
