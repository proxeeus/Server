-- ===========================================================================
-- Event contracts, part 2 (^ring): how a bot earns the Ring of Dain Frostreaver IV
--
-- Rows only. Needs 2026_12_24_bots_event_contracts.sql, which makes the tables
-- and explains them. A level 60 bot does the errands of rings 1 to 9 in its free
-- time, then starts the Ring War itself (^ring summon at Sentry Badain). If it is
-- in the fight when Narandi dies, it gets the 10th ring from Seneschal Aldikar.
-- zone/bot_events.cpp, and greatdivide/encounters/ring_war.lua in the quests.
--
-- Of this event, boss_x and boss_y are the place of Sentry Badain, where the war
-- is started, and piece is empty: the bot needs the victory, nothing from the
-- corpse. The turn-in is the Seneschal Aldikar of Icewell Keep. The one who stands
-- in the Great Divide for 30 minutes after a victory does it too; the server
-- knows him.
--
-- People and deeds come from the scripts in eastwastes, thurgadinb and
-- greatdivide, places from spawn2 (checked 2026-12-24).
--
-- The time is a server rule, 48 hours by default. For testing, errands of 60
-- seconds, set just before the first start with the new server (an older one
-- deletes rules it does not know):
--   REPLACE INTO `rule_values` (`ruleset_id`, `rule_name`, `rule_value`)
--     VALUES (1, 'Bots:RingErrandSeconds', '60');
-- Later, or while the server runs: change it there and use #reload rules.
--
-- Texts are shown by the 2001 client: plain ASCII, and short. Re-runnable: rows
-- you edited are kept.
-- ===========================================================================

INSERT IGNORE INTO `bot_event_defs`
	(`event`, `item_id`, `same_items`, `boss_name`, `boss_zone`, `boss_zone_name`, `boss_x`, `boss_y`, `piece`,
	 `turnin_npc_id`, `turnin_where`, `turnin_zone`, `npc_text`, `finish_text`)
VALUES
	(1, 30385, '30385', 'Narandi the Wretched', 'greatdivide', 'the Great Divide', 141, -1086, '',
	 129000, 'Seneschal Aldikar in Icewell Keep', 'thurgadinb',
	 'Thurgadin stands because you fought for it. Please accept this ring on behalf of the Dain. May its effect aid you as you have aided us.',
	 'The tenth ring! The Ring of Dain Frostreaver IV is mine!');

INSERT IGNORE INTO `bot_event_bosses` (`event`, `npc_type_id`) VALUES
	(1, 118145);

INSERT IGNORE INTO `bot_event_steps` (`event`, `step`, `text`) VALUES
	(1, 1, 'Garadain Glacierbane could not sleep without his hunting blanket, so I sewed him a new one. I have the first ring. It is only copper.'),
	(1, 2, 'Garadain''s nephew Boridain ran off to hunt a rabid kodiak. I killed the beast before it got him. My ring is silver now.'),
	(1, 3, 'The Ry''Gorr wanted to raid the Coldain camp. I took the orders from their messenger, and brought Garadain the head of Scarbrow.'),
	(1, 4, 'A whole Coldain strike force died because Rodrick betrayed it. He has paid for that. And Corbin Blackwell is out of his cell.'),
	(1, 5, 'Chief Ry''Gorr is dead, and so are the traitors of Thurgadin. The Dain gave me the ninth ring, and then his Declaration of War.');

SELECT
	(SELECT COUNT(*) FROM `bot_event_defs`   WHERE `event` = 1) AS ring_1,
	(SELECT COUNT(*) FROM `bot_event_bosses` WHERE `event` = 1) AS bosses_1,
	(SELECT COUNT(*) FROM `bot_event_steps`  WHERE `event` = 1) AS steps_5;

-- Every NPC and item above must exist here: expect no rows.
SELECT b.`event`, b.`npc_type_id` AS missing_npc
FROM `bot_event_bosses` b LEFT JOIN `npc_types` n ON n.`id` = b.`npc_type_id`
WHERE b.`event` = 1 AND n.`id` IS NULL;

SELECT d.`event` AS event_with_missing_item_or_npc
FROM `bot_event_defs` d
LEFT JOIN `items` i ON i.`id` = d.`item_id`
LEFT JOIN `npc_types` n ON n.`id` = d.`turnin_npc_id`
WHERE d.`event` = 1 AND (i.`id` IS NULL OR n.`id` IS NULL);
