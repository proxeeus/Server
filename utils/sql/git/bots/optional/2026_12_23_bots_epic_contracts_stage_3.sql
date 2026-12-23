-- ===========================================================================
-- Epic contracts (^epic), stage 3: cleric, druid, monk, shaman, necromancer,
-- wizard, magician and enchanter
--
-- Run 2026_12_23_bots_epic_contracts.sql first: it makes the tables and explains
-- them. This file only adds rows. Zones read these tables once, so restart the
-- zones afterwards. Re-runnable: rows you edited are kept.
--
-- The pieces, bosses, people and places come from the quest scripts, the loot
-- tables, EverQuest.chm and, for the druid and the necromancer (not in the
-- .chm), the local P99 wiki (checked 2026-12-23).
--
-- Called with ^epic summon:
--   Zordak Ragefire  Nagafen's Lair. Two fights: 32084 comes where 32038 stands,
--                    and his death script (soldungb/#Zordak_Ragefire.lua) brings
--                    Zordakalicus 32085, who has the heart.
--   Vorash           Lake of Ill Omen. Two fights: 85211 comes where the Astral
--                    Projection stands, and his death script (Vorash.pl) brings
--                    Xenevorash 85208, who has the fangs.
--   Lord Rak`Ashiir  90174, City of Mist: comes in 10% of the cases when a black
--                    reaver dies (a_black_reaver.lua). This is the spot of the
--                    reaver on the ground floor.
-- For the two double fights the row has the LAST form: its death counts. The
-- server starts them with the first one (kTwoForms in zone/bot_epics.cpp), and
-- needs lakeofillomen/Vorash.pl with quest::unique_spawn: quest::spawn brings a
-- second Xenevorash, with loot.
--
-- The Master of Elements is called, like Stanos Herkanor for the rogue: Kihun
-- Solstin does it in the quest too (airplane/Kihun_Solstin.lua). All other
-- turn-in NPCs spawn on their own. The Spirit Sentinel with the spear is 94141,
-- the one in the pond, not 94052.
--
-- Texts are shown by the 2001 client: plain ASCII, and short.
-- ===========================================================================

-- 2 = cleric, 6 = druid, 7 = monk, 10 = shaman, 11 = necromancer, 12 = wizard,
-- 13 = magician, 14 = enchanter
INSERT IGNORE INTO `bot_epic_classes`
	(`class`, `item_1`, `item_2`, `alt_item`, `player_items`, `turnin_npc_id`, `turnin_where`, `turnin_zone`,
	 `caller_npc_id`, `call_x`, `call_y`, `call_z`, `call_heading`, `npc_text`, `finish_text`)
VALUES
	(2, 5532, 0, 0, '5532', 96033, 'Omat Vastsea in Timorous Deep', 'timorous',
	 0, 0, 0, 0, 0,
	 'I see now that Zordak Ragefire and the exiled elder dragon Zordakalicus were the same being. That explains how he resisted our attempts to divine his affairs and past.',
	 'The Avatar of Water found me worthy. The Water Sprinkler of Nem Ankh is mine!'),
	(6, 20490, 0, 0, '20490', 13061, 'Xanuusus in North Karana', 'northkarana',
	 0, 0, 0, 0, 0,
	 'With this the spirits of the lands are now free from the corruption of the dark gods. Take this weapon that you may continue to watch over the balance of nature.',
	 'The spirits of the land are free, and the Nature Walkers Scimitar is mine!'),
	(7, 10652, 0, 0, '10652', 95105, 'Kaiaren in Trakanon''s Teeth', 'trakanon',
	 0, 0, 0, 0, 0,
	 'I honestly did not believe you could have defeated Vorash. I will sew these fangs into magical fist wraps and they shall be yours. Remember Xenevorash.',
	 'Kaiaren has sewn the fangs into the wraps. The Celestial Fists are mine!'),
	(10, 10651, 0, 0, '10651', 94141, 'the Spirit Sentinel in the pond of the Emerald Jungle', 'emeraldjungle',
	 0, 0, 0, 0, 0,
	 'We have kept it since then and now we wish you to have it. When you strike with it, you must have the same singularity of purpose as did Thalger when he defeated Miragul''s mantle.',
	 'The spirits trust me with their greatest treasure. The Spear of Fate is mine!'),
	(11, 20544, 0, 0, '20544', 51048, 'Kazen Fecae in Lake Rathetear', 'lakerathe',
	 0, 0, 0, 0, 0,
	 'Enjoy your toy, I have no more need of you as a servant.',
	 'Kazen kept his promise. The Scythe of the Shadowed Soul is mine!'),
	(12, 14341, 0, 0, '14341', 80023, 'Solomen in the Temple of Solusek Ro', 'soltemple',
	 0, 0, 0, 0, 0,
	 'You actually did it! I never would have thought that anyone could have truly followed this path. Take this staff and know that you have made Solusek Ro and all wizards proud this day.',
	 'Four staves have become one. The Staff of the Four is mine!'),
	(13, 28034, 0, 0, '28034,19436', 71040, 'Kihun Solstin in the Plane of Sky, who can call the Master of Elements', 'airplane',
	 71055, 604.5, 1346.3, -766, 0,
	 'You... are.. balanced... and.. powerful.. for.. a.. mortal... Take.. take.. seize.. this.. Orb... for.. you.. are.. worthy.. of.. reward..',
	 'All four elements are in balance. The Orb of Mastery is mine!'),
	(14, 10650, 0, 0, '10650', 87065, 'Jeb Lumsed in the Burning Wood, who hides as a sarnak imitator', 'burningwood',
	 0, 0, 0, 0, 0,
	 'The path you trod was long and hard. Now you are worthy to bear the Serpent. Use it well.',
	 'Jeb Lumsed has crafted the Serpent for me. The Staff of the Serpent is mine!');

INSERT IGNORE INTO `bot_epic_bosses`
	(`class`, `npc_type_id`, `sort`, `name`, `zone`, `zone_name`, `piece`, `triggered`, `x`, `y`, `z`, `heading`)
VALUES
	(2,   32085, 1, 'Zordak Ragefire',   'soldungb',      'Nagafen''s Lair',     'heart of the High Plasmatic Priest', 1, -319.3, -1387, -42.2, 45.75),
	(2,  103056, 2, 'Overking Bathezid', 'chardok',       'Chardok',             'Singed Scroll',                      0, 0, 0, 0, 0),
	(6,   96363, 1, 'Faydedar',          'timorous',      'Timorous Deep',       'Pod of Seawater',                    0, 0, 0, 0, 0),
	(7,   85208, 1, 'Vorash',            'lakeofillomen', 'the Lake of Ill Omen', 'pair of Demon Fangs',               1, -542, -807, 79.13, 0),
	(10,  90174, 1, 'Lord Rak`Ashiir',   'citymist',      'the City of Mist',    'Iksar Scale',                        1, 421, 1, 6.25, 373),
	(11,  72004, 1, 'Fright',            'fearplane',     'the Plane of Fear',   'Slime Blood of Cazic Thule',         0, 0, 0, 0, 0),
	(11,  72000, 2, 'Dread',             'fearplane',     'the Plane of Fear',   'Slime Blood of Cazic Thule',         0, 0, 0, 0, 0),
	(11,  72002, 3, 'Terror',            'fearplane',     'the Plane of Fear',   'Slime Blood of Cazic Thule',         0, 0, 0, 0, 0),
	(11,  76019, 4, 'Magi P`Tasa',       'hateplane',     'the Plane of Hate',   'Eye of Innoruuk',                    0, 0, 0, 0, 0),
	(12, 102112, 1, 'Venril Sathir',     'karnor',        'Karnor''s Castle',    'Gnarled Staff',                      0, 0, 0, 0, 0),
	(12,  64001, 2, 'Phinigel Autropos', 'kedge',         'Kedge Keep',          'Blue Crystal Staff',                 0, 0, 0, 0, 0),
	(13,  76019, 1, 'Magi P`Tasa',       'hateplane',     'the Plane of Hate',   'Staff of Elemental Mastery: Earth',  0, 0, 0, 0, 0),
	(13,  64001, 2, 'Phinigel Autropos', 'kedge',         'Kedge Keep',          'Staff of Elemental Mastery: Water',  0, 0, 0, 0, 0),
	(14,  78070, 1, 'the Tangrin',       'fieldofbone',   'the Field of Bone',   'Sands of the Mystics',               0, 0, 0, 0, 0),
	(14,  72001, 2, 'the Wraith of a Shissar', 'fearplane', 'the Plane of Fear', 'Head of the Serpent',                0, 0, 0, 0, 0);

INSERT IGNORE INTO `bot_epic_steps` (`class`, `step`, `text`) VALUES
	(2, 1, 'Shmendrik Lavawalker wanted the crown of the goblin king of Lake Rathetear. I brought it, and learned that he serves the Tyrant of Fire.'),
	(2, 2, 'Natasha Whitewater gave me a sea shell for High Priest Omat Vastsea in Timorous Deep. The waters had told him that I would come.'),
	(2, 3, 'A Plasmatic Priest hid in the Temple of Solusek Ro. A coral statue broke his power, and I took his robe to Omat.'),
	(2, 4, 'The sarnak summoned Ixiblat Fer in the Burning Wood. I have his sceptre, but Naxot Deepwater gave her life in that fight.'),
	(2, 5, 'Natasha mourned for Naxot. Then she gave me a shimmering pearl, to hand to Zordak Ragefire himself.'),
	(6, 1, 'Telin Darkforest sent me out with a worn note. It ended in East Karana, where I took a fleshbound tome from a dark elf corruptor.'),
	(6, 2, 'I foraged a root, a heartfruit, a mushroom and mudroot in four lands, and mixed them in a tin bowl for Ella Foodcrafter.'),
	(6, 3, 'Ella needed an ancient bowl too. The pattern came from Alrik Farsight, the powder from Niera Farbreeze and the clay from Kinlo Strongarm.'),
	(6, 4, 'Ella Foodcrafter gave me an elaborate scimitar for a warmly glowing stone. Now I have to cleanse the spirits of the lands.'),
	(6, 5, 'The spirits of Antonica and Faydwer are cleansed. Yeka Ias and Silox Azrix helped me with them.'),
	(7, 1, 'I found the book Immortals in the Skyfire Mountains. Tomekeeper Danl in Erudin gave me a reference for it.'),
	(7, 2, 'Lheao in Timorous Deep wanted proof that I am a master of the Whistling Fists. Then he trusted me with the book of the Celestial Fists.'),
	(7, 3, 'Kaiaren attacked me when he saw the book. I had to find his true form, and he told me how to challenge the Fists.'),
	(7, 4, 'I have beaten Eejag, the Fist of Fire, in the Lavastorm Mountains, and Gwan, the Fist of Air, in the Plane of Sky.'),
	(7, 5, 'Trunt, the Fist of Earth, slept as an ogre in the Mines of Nurga. For his head I was given the Eye of Kaiaren.'),
	(10, 1, 'A lesser spirit gave me a tiny gem for Bondl Felligan in North Freeport. He led me to the greater spirits.'),
	(10, 2, 'I waited for the spirits at the bottom of Erud''s Crossing. That was the test of patience.'),
	(10, 3, 'I brought Envy, Woe and Marr''s Promise to the wandering spirit. They came from Glaron the Wicked and Tabien the Goodly.'),
	(10, 4, 'The Black Dire of Mistmoore was once a brother of the spirits. The Spirit Sentinel wept, and made boots from his pelt for me.'),
	(10, 5, 'I know now how Torsis fell. A minion of Cazic-Thule took the daughter of the king, and the king lost his faith.'),
	(11, 1, 'Kazen Fecae wanted the head of Sir Edwin Motte, a knight who only pretends to be good. Now I am his apprentice.'),
	(11, 2, 'Venenzi Oberzendi can not bear that Najena wears the same robe. I brought her that robe, and got the reagents for it.'),
	(11, 3, 'The sarnak in Chardok guard the manisi herb. I took one from them, and Ssessthrass refined it for me.'),
	(11, 4, 'Kazen tested me against his own creations. A tortured soul had the Symbol of Insanity, and I have it now.'),
	(11, 5, 'Drendico Metalbones is quite mad, but he knows the reagents Kazen needs. I already have the Cloak of Spiroc Feathers.'),
	(12, 1, 'Solomen sent me to Camin in Erudin. It cost me a thousand platinum to hear about the four followers of Solusek Ro.'),
	(12, 2, 'Dargon, who sells potions in Halas, is really Arantir Karondor, one of the four. A potion gave him away.'),
	(12, 3, 'I took a ring from Arantir to Challice in Felwithe. She never loved him, and I had to bring it back.'),
	(12, 4, 'Kandin Firepot sent a golem to the Plane of Fear, and it broke down. My repair made it angry, but I got the oil he wanted.'),
	(12, 5, 'Kandin gave me the staff of his dead brother Gabstik, who was one of the four too.'),
	(13, 1, 'Rykas in Lake Rathetear told me of Trilith Magi`kot, and sent me to Jahsohn Aksot in the Commonlands with a token.'),
	(13, 2, 'I found the three torn pages of Magi`kot, in Kithicor Forest, the Estate of Unrest and Lower Guk. Jahsohn put them together.'),
	(13, 3, 'Walnan gave me the Power of the Elements, and Akksstaff the Words of Mastery. Now Rykas has told me about the power of the orb.'),
	(13, 4, 'Jennus Lyklobar in the Skyfire Mountains gave me the Element of Fire, for a torch, a wand and burning embers.'),
	(13, 5, 'Kihun Solstin gave me the Element of Wind. He wanted a crown from the Plane of Sky, a binder and a cloak of pegasus feathers.'),
	(14, 1, 'Stofo Olan in Erudin could not copy his notes without a mechanical pen, ink of the dark and white paper. I found him all three.'),
	(14, 2, 'A sarnak imitator in the Burning Wood is really Jeb Lumsed. He gave me his seal, to show to the masters of enchantment.'),
	(14, 3, 'Modani Qu`Loni gave me the first piece of the staff. I had to bring Joren Nobleheart the head of a sarnak prince for a chalice.'),
	(14, 4, 'Mizzle Gepple hides as a clockwork in Ak`Anon. He gave me the second piece for a spoon, a key, a scroll and a book.'),
	(14, 5, 'Nadia Starfeast gave me the third piece. Four creatures had to be charmed to enchant her dull gems.');

SELECT
	(SELECT COUNT(*) FROM `bot_epic_classes` WHERE `class` IN (2, 6, 7, 10, 11, 12, 13, 14)) AS classes_8,
	(SELECT COUNT(*) FROM `bot_epic_bosses`  WHERE `class` IN (2, 6, 7, 10, 11, 12, 13, 14)) AS bosses_15,
	(SELECT COUNT(*) FROM `bot_epic_steps`   WHERE `class` IN (2, 6, 7, 10, 11, 12, 13, 14)) AS steps_40;

-- Every NPC and item above must exist here: expect no rows.
SELECT b.`class`, b.`npc_type_id`, b.`name` AS missing_npc
FROM `bot_epic_bosses` b LEFT JOIN `npc_types` n ON n.`id` = b.`npc_type_id`
WHERE n.`id` IS NULL;

SELECT c.`class` AS class_with_missing_item_or_npc
FROM `bot_epic_classes` c
LEFT JOIN `items` i ON i.`id` = c.`item_1`
LEFT JOIN `items` j ON j.`id` = c.`item_2`
LEFT JOIN `npc_types` n ON n.`id` = c.`turnin_npc_id`
LEFT JOIN `npc_types` k ON k.`id` = c.`caller_npc_id`
WHERE i.`id` IS NULL OR n.`id` IS NULL OR (c.`item_2` != 0 AND j.`id` IS NULL)
   OR (c.`caller_npc_id` != 0 AND k.`id` IS NULL);
