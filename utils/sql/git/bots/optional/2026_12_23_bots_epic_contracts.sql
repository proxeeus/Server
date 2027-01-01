-- ===========================================================================
-- Epic contracts (^epic): how a bot earns the epic of its class
--
-- A level 60 bot does the errands of its epic quest in its free time (while it
-- is camped), then names one boss. The player's raid kills that boss with the
-- bot taking part, and the bot finishes its epic at the quest NPC. The epic
-- goes into that bot's vault and never to the player. zone/bot_epics.cpp.
--
--   bot_epic_contracts  one row per bot. state: 0 errands, 1 ready for the
--                       boss, 2 boss killed, 3 done, 4 on its way to finish alone
--                       (after 2). Times are unix times.
--   bot_epic_classes    per class: the epic and where it is finished. A class
--                       without a row (or enabled = 0) has no contract yet.
--   bot_epic_bosses     the bosses, in order. class 0 = the pool every class
--                       falls back to. triggered = 1: ^epic summon starts the
--                       fight, at x, y, z in that zone.
--   bot_epic_steps      what the bot tells about its errands, in order. The
--                       steps are equal shares of Bots:EpicErrandSeconds.
--   bot_epic_finished   classes whose real epic a player character has owned.
--                       Written by the server.
--
-- Stage 1: warrior and rogue. The pieces, bosses and people come from the quest
-- scripts and the loot tables (checked 2026-12-23).
--
-- Texts are shown by the 2001 client: plain ASCII, and short.
--
-- Until these tables exist, ^epic says so and nothing else changes. Needs
-- 2026_10_20_bots_bot_vault.sql. Re-runnable: rows you edited are kept.
-- ===========================================================================

SELECT COUNT(*) AS bot_epic_tables_already_present
FROM information_schema.tables
WHERE table_schema = DATABASE()
  AND table_name LIKE 'bot\_epic\_%';

CREATE TABLE IF NOT EXISTS `bot_epic_contracts` (
	`bot_id`         INT UNSIGNED     NOT NULL,
	`owner_id`       INT UNSIGNED     NOT NULL,
	`class`          TINYINT UNSIGNED NOT NULL,
	`state`          TINYINT UNSIGNED NOT NULL DEFAULT 0,
	`errand_seconds` INT UNSIGNED     NOT NULL DEFAULT 0,
	`credited_at`    INT UNSIGNED     NOT NULL DEFAULT 0,
	`steps_told`     TINYINT UNSIGNED NOT NULL DEFAULT 0,
	`boss_npc_id`    INT UNSIGNED     NOT NULL DEFAULT 0,
	`summoned_at`    INT UNSIGNED     NOT NULL DEFAULT 0,
	`started_at`     INT UNSIGNED     NOT NULL DEFAULT 0,
	`ready_at`       INT UNSIGNED     NOT NULL DEFAULT 0,
	`killed_at`      INT UNSIGNED     NOT NULL DEFAULT 0,
	`finished_at`    INT UNSIGNED     NOT NULL DEFAULT 0,
	`reminded_at`    INT UNSIGNED     NOT NULL DEFAULT 0  COMMENT 'last told the owner what it waits for',
	`reminded_zone`  INT UNSIGNED     NOT NULL DEFAULT 0,
	PRIMARY KEY (`bot_id`),
	KEY `owner_class` (`owner_id`, `class`),
	KEY `boss_state` (`boss_npc_id`, `state`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS `bot_epic_classes` (
	`class`         TINYINT UNSIGNED NOT NULL,
	`enabled`       TINYINT UNSIGNED NOT NULL DEFAULT 1,
	`item_1`        INT UNSIGNED     NOT NULL,
	`item_2`        INT UNSIGNED     NOT NULL DEFAULT 0,
	`alt_item`      INT UNSIGNED     NOT NULL DEFAULT 0  COMMENT 'other form, for ^epic swap',
	`player_items`  VARCHAR(128)     NOT NULL DEFAULT '' COMMENT 'any of these on the player = finished the real quest',
	`turnin_npc_id` INT UNSIGNED     NOT NULL DEFAULT 0,
	`turnin_where`  VARCHAR(128)     NOT NULL DEFAULT '' COMMENT 'Take me to ...',
	`turnin_zone`   VARCHAR(32)      NOT NULL DEFAULT '' COMMENT 'short name: arriving there, the bot reminds its owner',
	`caller_npc_id` INT UNSIGNED     NOT NULL DEFAULT 0  COMMENT 'next to this NPC the turn-in NPC is called',
	`call_x`        FLOAT            NOT NULL DEFAULT 0,
	`call_y`        FLOAT            NOT NULL DEFAULT 0,
	`call_z`        FLOAT            NOT NULL DEFAULT 0,
	`call_heading`  FLOAT            NOT NULL DEFAULT 0,
	`npc_text`      VARCHAR(255)     NOT NULL DEFAULT '' COMMENT 'said by the turn-in NPC',
	`finish_text`   VARCHAR(255)     NOT NULL DEFAULT '' COMMENT 'said by the bot',
	PRIMARY KEY (`class`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS `bot_epic_bosses` (
	`class`       TINYINT UNSIGNED  NOT NULL COMMENT '0 = pool for every class',
	`npc_type_id` INT UNSIGNED      NOT NULL,
	`sort`        SMALLINT UNSIGNED NOT NULL DEFAULT 0,
	`name`        VARCHAR(64)       NOT NULL,
	`zone`        VARCHAR(32)       NOT NULL,
	`zone_name`   VARCHAR(64)       NOT NULL,
	`piece`       VARCHAR(64)       NOT NULL DEFAULT '' COMMENT 'what the bot still needs from it',
	`triggered`   TINYINT UNSIGNED  NOT NULL DEFAULT 0,
	`x`           FLOAT             NOT NULL DEFAULT 0,
	`y`           FLOAT             NOT NULL DEFAULT 0,
	`z`           FLOAT             NOT NULL DEFAULT 0,
	`heading`     FLOAT             NOT NULL DEFAULT 0,
	PRIMARY KEY (`class`, `npc_type_id`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS `bot_epic_steps` (
	`class` TINYINT UNSIGNED NOT NULL,
	`step`  TINYINT UNSIGNED NOT NULL,
	`text`  VARCHAR(255)     NOT NULL,
	PRIMARY KEY (`class`, `step`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS `bot_epic_finished` (
	`character_id` INT UNSIGNED     NOT NULL,
	`class`        TINYINT UNSIGNED NOT NULL,
	PRIMARY KEY (`character_id`, `class`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- 1 = warrior, 9 = rogue
INSERT IGNORE INTO `bot_epic_classes`
	(`class`, `item_1`, `item_2`, `alt_item`, `player_items`, `turnin_npc_id`, `turnin_where`, `turnin_zone`,
	 `caller_npc_id`, `call_x`, `call_y`, `call_z`, `call_heading`, `npc_text`, `finish_text`)
VALUES
	(1, 10909, 10910, 10908, '10908,10909,10910', 10117, 'Kargek Redblade in East Freeport', 'freporte',
	 0, 0, 0, 0, 0, '',
	 'Both blades and both hilts are in the Red Scabbard. The Blade of Tactics and the Blade of Strategy are mine!'),
	(9, 11057, 0, 0, '11057', 5088, 'Anson McBale in Highpass Hold, who can call Stanos Herkanor', 'highpass',
	 5037, 336, 10, 45, 450,
	 'Take this wretched blade, I can bear it no longer. I must warn you, I feel it carries Innoruuk''s curse; all who are near it learn the meaning of hate.',
	 'Stanos kept his word. The Ragebringer is mine!');

INSERT IGNORE INTO `bot_epic_bosses`
	(`class`, `npc_type_id`, `sort`, `name`, `zone`, `zone_name`, `piece`, `triggered`, `x`, `y`, `z`, `heading`)
VALUES
	(1, 103055, 1, 'Queen Velazul Di`zok', 'chardok',       'Chardok',             'Ancient Blade',            0, 0, 0, 0, 0),
	(1,  72004, 2, 'Fright',               'fearplane',     'the Plane of Fear',   'Ball of Everliving Golem', 0, 0, 0, 0, 0),
	(1,  72000, 3, 'Dread',                'fearplane',     'the Plane of Fear',   'Ball of Everliving Golem', 0, 0, 0, 0, 0),
	(1,  72002, 4, 'Terror',               'fearplane',     'the Plane of Fear',   'Ball of Everliving Golem', 0, 0, 0, 0, 0),
	(1,  91093, 5, 'Talendor',             'skyfire',       'the Skyfire Mountains', 'Red Dragon Scales',      0, 0, 0, 0, 0),
	(1,  94009, 6, 'Severilous',           'emeraldjungle', 'the Emerald Jungle',  'Green Dragon Scales',      0, 0, 0, 0, 0),
	(9,  20252, 1, 'General V`ghera',      'kithicor',      'Kithicor Forest',     'General''s Pouch',         1, 2316, 797, 275, 387),
	(9,  64001, 2, 'Phinigel Autropos',    'kedge',         'Kedge Keep',          'Robe of the Kedge',        0, 0, 0, 0, 0),
	(0,  64001,  1, 'Phinigel Autropos',   'kedge',         'Kedge Keep',             '', 0, 0, 0, 0, 0),
	(0, 102112,  2, 'Venril Sathir',       'karnor',        'Karnor''s Castle',       '', 0, 0, 0, 0, 0),
	(0,  89154,  3, 'Trakanon',            'sebilis',       'the Ruins of Sebilis',   '', 0, 0, 0, 0, 0),
	(0,  76011,  4, 'the Maestro of Rancor', 'hateplane',   'the Plane of Hate',      '', 0, 0, 0, 0, 0),
	(0,  72004,  5, 'Fright',              'fearplane',     'the Plane of Fear',      '', 0, 0, 0, 0, 0),
	(0,  72000,  6, 'Dread',               'fearplane',     'the Plane of Fear',      '', 0, 0, 0, 0, 0),
	(0,  72002,  7, 'Terror',              'fearplane',     'the Plane of Fear',      '', 0, 0, 0, 0, 0),
	(0,  96363,  8, 'Faydedar',            'timorous',      'Timorous Deep',          '', 0, 0, 0, 0, 0),
	(0,  94009,  9, 'Severilous',          'emeraldjungle', 'the Emerald Jungle',     '', 0, 0, 0, 0, 0),
	(0,  91093, 10, 'Talendor',            'skyfire',       'the Skyfire Mountains',  '', 0, 0, 0, 0, 0),
	(0,  86014, 11, 'Gorenaire',           'dreadlands',    'the Dreadlands',         '', 0, 0, 0, 0, 0);

INSERT IGNORE INTO `bot_epic_steps` (`class`, `step`, `text`) VALUES
	(1, 1, 'Kargek Redblade sent me to the Feerrott with a sealed note for Oknoggin Stonesmacker. All I got was a tiny lute, thrown at me.'),
	(1, 2, 'I met Kargek''s brother Tenal in East Karana. He tested me first: I had to bring him a goblin''s heart, a Heart of Frost.'),
	(1, 3, 'Denken Strongpick had an ancient sword blade in the Ocean of Tears. It cost me two rebreathers, a block of permafrost and a keg of Vox Tail Ale.'),
	(1, 4, 'Old Mentrax Mountainbone gave me rejesiam ore for a new monocle. Wenden Blackhammer needs it to mend a dragon head hilt.'),
	(1, 5, 'Wenden set a diamond, a black sapphire and a jacinth into the other dragon head hilt. It is a fine piece of work.'),
	(9, 1, 'Malka Rale was stuck in the sewers of Qeynos. I took her pouch to Vilnius the Small in West Karana, and now I work for him.'),
	(9, 2, 'Vilnius had me collect four swords, one of them from the king of the frogloks. He paid me with a Jagged Diamond Dagger.'),
	(9, 3, 'Vilnius sent me after rare robes, and then rapiers. His collectors never have enough.'),
	(9, 4, 'Stanos Herkanor wants to clear his name. I picked the pockets of two guildmasters, in Kaladim and in Neriak, for the halves of a parchment.'),
	(9, 5, 'Yendar Starpyre translated the parchment, and Renux Herkanor stole it from under my nose. I got it back.');

SELECT
	(SELECT COUNT(*) FROM `bot_epic_classes`) AS classes_2,
	(SELECT COUNT(*) FROM `bot_epic_bosses`)  AS bosses_19,
	(SELECT COUNT(*) FROM `bot_epic_steps`)   AS steps_10;

-- Every NPC and item above must exist here: expect no rows.
SELECT b.`class`, b.`npc_type_id`, b.`name` AS missing_npc
FROM `bot_epic_bosses` b LEFT JOIN `npc_types` n ON n.`id` = b.`npc_type_id`
WHERE n.`id` IS NULL;

SELECT c.`class` AS class_with_missing_item_or_npc
FROM `bot_epic_classes` c
LEFT JOIN `items` i ON i.`id` = c.`item_1`
LEFT JOIN `npc_types` n ON n.`id` = c.`turnin_npc_id`
WHERE i.`id` IS NULL OR n.`id` IS NULL;
