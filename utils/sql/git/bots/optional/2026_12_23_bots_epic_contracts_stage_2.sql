-- ===========================================================================
-- Epic contracts (^epic), stage 2: paladin, ranger, Shadow Knight and bard
--
-- Run 2026_12_23_bots_epic_contracts.sql first: it makes the tables and explains
-- them. This file only adds rows. Zones read these tables once, so restart the
-- zones afterwards. Re-runnable: rows you edited are kept.
--
-- The pieces, bosses, people and places come from the quest scripts, the loot
-- tables and EverQuest.chm (checked 2026-12-23).
--
-- Called with ^epic summon, both where the quest itself spawns them:
--   Lhranc   90187, City of Mist (citymist/Lhranc.pl). When he dies, his own
--            script brings Marl Kastane to that spot, so the first Shadow Knight
--            can finish there. Marl also lives in Toxxulia Forest.
--   Miragul  30134, Everfrost: where the Lich of Miragul spawns, who turns into
--            him in the quest (everfrost/Lich_of_Miragul.lua).
--
-- All four turn-in NPCs spawn on their own, so nobody has to be called.
-- A thought destroyer comes in 30% of the cases when a scorn banshee dies
-- (hateplane/a_scorn_banshee.lua).
--
-- Texts are shown by the 2001 client: plain ASCII, and short.
-- ===========================================================================

-- 3 = paladin, 4 = ranger, 5 = Shadow Knight, 8 = bard
INSERT IGNORE INTO `bot_epic_classes`
	(`class`, `item_1`, `item_2`, `alt_item`, `player_items`, `turnin_npc_id`, `turnin_where`, `turnin_zone`,
	 `npc_text`, `finish_text`)
VALUES
	(3, 10099, 0, 0, '10099', 72078, 'Irak Altil, who wanders the Plane of Fear', 'fearplane',
	 'Your selflessness has made it possible to redeem my honor. Remember always your purity, devotion, and why you have sacrificed.',
	 'Irak Altil has his honor back, and the Fiery Defender is mine!'),
	-- Earthcaller is primary only, Swiftwind secondary only: keep this order.
	-- Earthcaller is the end of the quest, so only that one proves it.
	(4, 20488, 20487, 0, '20488', 13061, 'Xanuusus the treant in North Karana', 'northkarana',
	 'Thus is the link of hate broken between Innoruuk and the spirit of earth. Continue your vigil over nature''s balance.',
	 'Xanuusus has melded the emerald into my blade. Earthcaller and Swiftwind are mine!'),
	(5, 14383, 0, 0, '14383', 38214, 'Marl Kastane in Toxxulia Forest (he also comes to where Lhranc falls)', 'tox',
	 'Very good, I will go deliver this right away.',
	 'Marl Kastane has made his trade. Innoruuk''s Curse is mine!'),
	(8, 20542, 0, 0, '20542', 86097, 'Baldric Slezaf in the Dreadlands', 'dreadlands',
	 'I will put on a symphony the likes of which the gods have never seen. Please take this sword as a token of my gratitude.',
	 'Baldric has his music and his lute, and the Singing Short Sword is mine!');

INSERT IGNORE INTO `bot_epic_bosses`
	(`class`, `npc_type_id`, `sort`, `name`, `zone`, `zone_name`, `piece`, `triggered`, `x`, `y`, `z`, `heading`)
VALUES
	(3, 30134, 1, 'Miragul',                  'everfrost',  'Everfrost',             'robe of Miragul',                 1, -4477, 4228, -97, 0),
	(3, 76070, 2, 'a thought destroyer',      'hateplane',  'the Plane of Hate (kill scorn banshees)', 'Tainted Darksteel Breastplate', 0, 0, 0, 0, 0),
	(4, 76011, 1, 'the Maestro of Rancor',    'hateplane',  'the Plane of Hate',     'Shattered Emerald of Corruption', 0, 0, 0, 0, 0),
	(4, 76019, 2, 'Magi P`Tasa',              'hateplane',  'the Plane of Hate',     'Shattered Emerald of Corruption', 0, 0, 0, 0, 0),
	(4, 76043, 3, 'the Avatar of Abhorrence', 'hateplane',  'the Plane of Hate',     'Shattered Emerald of Corruption', 0, 0, 0, 0, 0),
	(4, 76044, 4, 'the Master of Spite',      'hateplane',  'the Plane of Hate',     'Shattered Emerald of Corruption', 0, 0, 0, 0, 0),
	(4, 76045, 5, 'the Mistress of Scorn',    'hateplane',  'the Plane of Hate',     'Shattered Emerald of Corruption', 0, 0, 0, 0, 0),
	(5, 90187, 1, 'Lhranc',                   'citymist',   'the City of Mist',      'token of Lhranc',                 1, 85.1, 0.9, 7.8, 384),
	(5, 72004, 2, 'Fright',                   'fearplane',  'the Plane of Fear',     'Soul Leech',                      0, 0, 0, 0, 0),
	(5, 72000, 3, 'Dread',                    'fearplane',  'the Plane of Fear',     'Soul Leech',                      0, 0, 0, 0, 0),
	(5, 72002, 4, 'Terror',                   'fearplane',  'the Plane of Fear',     'Soul Leech',                      0, 0, 0, 0, 0),
	(8, 89154, 1, 'Trakanon',                 'sebilis',    'the Ruins of Sebilis',  'Undead Dragongut Strings',        0, 0, 0, 0, 0),
	(8, 91093, 2, 'Talendor',                 'skyfire',    'the Skyfire Mountains', 'Red Dragon Scales',               0, 0, 0, 0, 0),
	(8, 86014, 3, 'Gorenaire',                'dreadlands', 'the Dreadlands',        'White Dragon Scales',             0, 0, 0, 0, 0),
	(8, 64001, 4, 'Phinigel Autropos',        'kedge',      'Kedge Keep',            'Kedge Backbone',                  0, 0, 0, 0, 0);

-- No step may claim a piece that a boss above still has.
INSERT IGNORE INTO `bot_epic_steps` (`class`, `step`, `text`) VALUES
	(3, 1, 'Irak Altil wanders the Plane of Fear, dead and without rest. Innoruuk twisted his sword, shield and breastplate. All three must be cleansed.'),
	(3, 2, 'The Keeper of the Tombs in the Hole had his sword. Reklon Gnallen in Erudin washed it in pure water from Freeport.'),
	(3, 3, 'Kirak Vil in the Nektulos Forest had his shield. It hurt the eyes of Elia the Pure in Felwithe, but she cleansed it.'),
	(3, 4, 'Jark, a miner in Kaladim, gave me a gem as clear as glass, for the breastplate. All I did was bring him his dinner.'),
	(3, 5, 'Inte Akera in the Plane of Sky asked for proof of nobility and sacrifice. I gave up Soulfire and Ghoulbane, and I have both blessings.'),
	(4, 1, 'Telin Darkforest in the Burning Woods says that something is twisting the forests. He sent me to find Faelin Bloodbriar, a wanderer.'),
	(4, 2, 'Faelin''s ring made a dark elf talk, Giz X''Tin in Kithicor. He confirmed it: Innoruuk is behind this.'),
	(4, 3, 'Arch Druid Althele called the druids together in East Karana. Innoruuk''s brood attacked, and I helped to stop them.'),
	(4, 4, 'Foloal Stormforest in Firiona Vie made the gem Nature''s Balance whole again. One half of it came from the corpse of Venril Sathir.'),
	(4, 5, 'I freed an ancient smith from his hammer in Kaladim, and he sharpened Telin''s old sword. Faelin set the gem into it: that is Swiftwind.'),
	(5, 1, 'Kurron Ni in the Overthere took my Darkforge armor and 900 platinum, and then wanted my head. I have his letter for Duriek Bloodpool in Paineel.'),
	(5, 2, 'Duriek is dying. I brought him a cough elixir from Smaka in Neriak, and a dusty tome that a ratman guarded in the Hole.'),
	(5, 3, 'Duriek knows how to corrupt a Ghoulbane. Teydar, below Qeynos, made the sheath for it from a decrepit hide and the spine of a drake.'),
	(5, 4, 'Marl Kastane told me of Lhranc, who slew his own brother Glohnor and was cursed for it. Now a prophecy says that Glohnor will rise again.'),
	(5, 5, 'I destroyed Kyrenna and the mummy of Glohnor in the Hole. Marl made the Will of Innoruuk from the wrappings.'),
	(8, 1, 'Baldric Slezaf dreams of a symphony, but pages 24 and 25 of the music are missing. He also wants a lute made by Forpar Fizfla.'),
	(8, 2, 'I ran Konia Swiftfoot''s torch race, from West Karana to Lake Rathetear. It won me half of page 24, and Mahlin''s bongos got me the rest.'),
	(8, 3, 'Kelkim Menkia gave me page 25. She wanted new strings for her lute: the guts of a chromodrac, a red wurm and an onyx drake.'),
	(8, 4, 'A cyclops in the Ocean of Tears had stolen Vedico Windwisper''s horn. I brought it back, and she wrote me a note for her friend Forpar.'),
	(8, 5, 'Forpar is working on the lute. I found him an amygdalan tendril in the Plane of Fear and a petrified werewolf skull in Karnor''s Castle.');

SELECT
	(SELECT COUNT(*) FROM `bot_epic_classes` WHERE `class` IN (3, 4, 5, 8)) AS classes_4,
	(SELECT COUNT(*) FROM `bot_epic_bosses`  WHERE `class` IN (3, 4, 5, 8)) AS bosses_15,
	(SELECT COUNT(*) FROM `bot_epic_steps`   WHERE `class` IN (3, 4, 5, 8)) AS steps_20;

-- Every NPC and item above must exist here: expect no rows.
SELECT b.`class`, b.`npc_type_id`, b.`name` AS missing_npc
FROM `bot_epic_bosses` b LEFT JOIN `npc_types` n ON n.`id` = b.`npc_type_id`
WHERE n.`id` IS NULL;

SELECT c.`class` AS class_with_missing_item_or_npc
FROM `bot_epic_classes` c
LEFT JOIN `items` i ON i.`id` = c.`item_1`
LEFT JOIN `items` j ON j.`id` = c.`item_2`
LEFT JOIN `npc_types` n ON n.`id` = c.`turnin_npc_id`
WHERE i.`id` IS NULL OR n.`id` IS NULL OR (c.`item_2` != 0 AND j.`id` IS NULL);
