-- ===========================================================================
-- Event contracts (^shawl, ^ring): how a bot earns the reward of a long quest line
--
-- Like the epic contracts, but for quests that are open to every class. A level
-- 60 bot does its errands in its free time (while it is camped), then needs one
-- fight. The player's raid wins it with the bot taking part, and the bot
-- finishes at the quest NPC, every bot for itself. The reward goes into that
-- bot's vault and never to the player. The contract takes nothing from the loot.
-- zone/bot_events.cpp.
--
--   bot_event_contracts one row per bot and event. state: 0 errands, 1 ready
--                       for the fight, 2 fight won, 3 done. Times are unix times.
--   bot_event_defs      per event: the reward, the fight and the turn-in.
--                       event 2 = the last Coldain prayer shawl, 1 = the 10th
--                       Coldain ring: its rows are in 2026_12_24_bots_event_ring.sql.
--                       enabled = 0 turns one off.
--   bot_event_bosses    the NPCs whose death counts.
--   bot_event_steps     what the bot tells about its errands, in order. The
--                       steps are equal shares of Bots:ShawlErrandSeconds.
--   bot_event_finished  events whose real reward a player character has owned.
--                       Written by the server.
--
-- The shawl: people, pieces and places come from the scripts in thurgadina and
-- eastwastes and from spawn2 (checked 2026-12-24). Klaggan Iceshard has two NPC
-- types on one spawn point, and carries the Royal Kromrif blood the rune needs.
--
-- The time is a server rule, 96 hours by default. For testing, errands of 60
-- seconds, set just before the first start with the new server (an older one
-- deletes rules it does not know):
--   REPLACE INTO `rule_values` (`ruleset_id`, `rule_name`, `rule_value`)
--     VALUES (1, 'Bots:ShawlErrandSeconds', '60');
-- Later, or while the server runs: change it there and use #reload rules.
--
-- Texts are shown by the 2001 client: plain ASCII, and short.
--
-- Until these tables exist, ^shawl says so and nothing else changes. Needs
-- 2026_10_20_bots_bot_vault.sql. Re-runnable: rows you edited are kept.
-- ===========================================================================

SELECT COUNT(*) AS bot_event_tables_already_present
FROM information_schema.tables
WHERE table_schema = DATABASE()
  AND table_name LIKE 'bot\_event\_%';

CREATE TABLE IF NOT EXISTS `bot_event_contracts` (
	`bot_id`         INT UNSIGNED     NOT NULL,
	`event`          TINYINT UNSIGNED NOT NULL,
	`owner_id`       INT UNSIGNED     NOT NULL,
	`state`          TINYINT UNSIGNED NOT NULL DEFAULT 0,
	`errand_seconds` INT UNSIGNED     NOT NULL DEFAULT 0,
	`credited_at`    INT UNSIGNED     NOT NULL DEFAULT 0,
	`steps_told`     TINYINT UNSIGNED NOT NULL DEFAULT 0,
	`started_at`     INT UNSIGNED     NOT NULL DEFAULT 0,
	`ready_at`       INT UNSIGNED     NOT NULL DEFAULT 0,
	`killed_at`      INT UNSIGNED     NOT NULL DEFAULT 0,
	`finished_at`    INT UNSIGNED     NOT NULL DEFAULT 0,
	`reminded_at`    INT UNSIGNED     NOT NULL DEFAULT 0  COMMENT 'last told the owner what it waits for',
	`reminded_zone`  INT UNSIGNED     NOT NULL DEFAULT 0,
	PRIMARY KEY (`bot_id`, `event`),
	KEY `owner_event` (`owner_id`, `event`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS `bot_event_defs` (
	`event`          TINYINT UNSIGNED NOT NULL,
	`enabled`        TINYINT UNSIGNED NOT NULL DEFAULT 1,
	`item_id`        INT UNSIGNED     NOT NULL,
	`same_items`     VARCHAR(128)     NOT NULL DEFAULT '' COMMENT 'as good or better: a bot with one needs no contract, a player with one has finished the real quest',
	`boss_name`      VARCHAR(64)      NOT NULL,
	`boss_zone`      VARCHAR(32)      NOT NULL COMMENT 'short name: arriving there, the bot reminds its owner',
	`boss_zone_name` VARCHAR(64)      NOT NULL,
	`boss_x`         FLOAT            NOT NULL DEFAULT 0,
	`boss_y`         FLOAT            NOT NULL DEFAULT 0,
	`piece`          VARCHAR(64)      NOT NULL DEFAULT '' COMMENT 'what the bot still needs from it',
	`turnin_npc_id`  INT UNSIGNED     NOT NULL DEFAULT 0,
	`turnin_where`   VARCHAR(128)     NOT NULL DEFAULT '' COMMENT 'Take me to ...',
	`turnin_zone`    VARCHAR(32)      NOT NULL DEFAULT '' COMMENT 'short name: arriving there, the bot reminds its owner',
	`npc_text`       VARCHAR(255)     NOT NULL DEFAULT '' COMMENT 'said by the turn-in NPC',
	`finish_text`    VARCHAR(255)     NOT NULL DEFAULT '' COMMENT 'said by the bot',
	PRIMARY KEY (`event`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS `bot_event_bosses` (
	`event`       TINYINT UNSIGNED NOT NULL,
	`npc_type_id` INT UNSIGNED     NOT NULL,
	PRIMARY KEY (`event`, `npc_type_id`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS `bot_event_steps` (
	`event` TINYINT UNSIGNED NOT NULL,
	`step`  TINYINT UNSIGNED NOT NULL,
	`text`  VARCHAR(255)     NOT NULL,
	PRIMARY KEY (`event`, `step`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS `bot_event_finished` (
	`character_id` INT UNSIGNED     NOT NULL,
	`event`        TINYINT UNSIGNED NOT NULL,
	PRIMARY KEY (`character_id`, `event`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- 8895 is the same shawl after the Dain has approved it. 1200, the Blessed one,
-- is its upgrade.
INSERT IGNORE INTO `bot_event_defs`
	(`event`, `item_id`, `same_items`, `boss_name`, `boss_zone`, `boss_zone_name`, `boss_x`, `boss_y`, `piece`,
	 `turnin_npc_id`, `turnin_where`, `turnin_zone`, `npc_text`, `finish_text`)
VALUES
	(2, 1199, '1199,8895,1200', 'Klaggan Iceshard', 'kael', 'Kael Drakkel', 1143, -840, 'Royal Kromrif Blood',
	 115016, 'Loremaster Borannin in Thurgadin', 'thurgadina',
	 'Incredible! Never before has an outlander been skilled and determined enough to craft our sacred rune.',
	 'The ink is dry, and the rune is on my shawl. The Runed Coldain Prayer Shawl is mine!');

INSERT IGNORE INTO `bot_event_bosses` (`event`, `npc_type_id`) VALUES
	(2, 113019),
	(2, 113251);

INSERT IGNORE INTO `bot_event_steps` (`event`, `step`, `text`) VALUES
	(2, 1, 'Loremaster Borannin wanted four toes of the Kromrif. He gave me a burlap shawl for them. It is thin, but it is a start.'),
	(2, 2, 'I filled a box with ten Kromrif heads. Borannin wants to win the yearly contest for the Dain''s trophy room. I have the cloth shawl now.'),
	(2, 3, 'Mordin Frostcleaver had me cook for half of Thurgadin, up to a snow griffin souffle for the Grand Historian. It earned me the woven shawl.'),
	(2, 4, 'I found Tanik Greskil hurt in the snow, and gave him a vial of velium vapors to get home. The fur-lined shawl was their thanks.'),
	(2, 5, 'I sewed crystalline silk and glowing shardwurm bile into my shawl. Rexx Frostweaver called it beautiful workmanship.'),
	(2, 6, 'A giant''s beard, siren''s hair, manticore manes and dire wolf whiskers make one spool of sacred thread. Betti Frostweaver liked my embroidery.'),
	(2, 7, 'I said the prayer to Brell and etched the rune, and its casing is ready. Now it needs the sacred ink, and that takes royal blood.');

SELECT
	(SELECT COUNT(*) FROM `bot_event_defs`   WHERE `event` = 2) AS shawl_1,
	(SELECT COUNT(*) FROM `bot_event_bosses` WHERE `event` = 2) AS bosses_2,
	(SELECT COUNT(*) FROM `bot_event_steps`  WHERE `event` = 2) AS steps_7;

-- Every NPC and item above must exist here: expect no rows.
SELECT b.`event`, b.`npc_type_id` AS missing_npc
FROM `bot_event_bosses` b LEFT JOIN `npc_types` n ON n.`id` = b.`npc_type_id`
WHERE n.`id` IS NULL;

SELECT d.`event` AS event_with_missing_item_or_npc
FROM `bot_event_defs` d
LEFT JOIN `items` i ON i.`id` = d.`item_id`
LEFT JOIN `npc_types` n ON n.`id` = d.`turnin_npc_id`
WHERE i.`id` IS NULL OR n.`id` IS NULL;
