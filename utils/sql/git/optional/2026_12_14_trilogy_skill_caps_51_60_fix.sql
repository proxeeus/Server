-- =====================================================================
-- Trilogy (v29c) skill caps, levels 51-60: 22 class/skill pairs corrected
-- =====================================================================
--
-- 2026_10_18_trilogy_skill_caps_rebuild.sql rebuilt skill_caps from the
-- client, but gave 22 class/skill pairs a wrong level-60 cap.  Levels 1-50
-- and every other pair were right.  The values below are what the client's
-- own code returns: eqgame.exe 0x4825b5 (tables) and 0x4a0ca1 + 0x480e8c
-- (cap at a level), executed for every class, skill and level.
--
--     level 60                                          was    client
--     Dual Wield   Warrior, Ranger, Bard, Rogue         210    245
--     Offense      Paladin, Shadow Knight, Bard         252    225
--     Parry        Paladin, Shadow Knight               230    205
--     Piercing     Paladin, Shadow Knight, Bard         240    225
--     Meditate     Paladin, Ranger, Shadow Knight       252    226
--     Channeling   Cleric, Druid, Shaman, Necromancer,
--                  Wizard, Magician, Enchanter          215    220
--
-- Above 50 the client climbs from the level-50 cap by
-- ceil((cap60 - cap50) / 10), at least 2, per level, up to the level-60 cap.
--
-- 171 rows change; nothing is added or deleted.  SAFE TO RE-RUN.  The rebuild
-- file itself is corrected too, so running it again gives the same table.
--
-- Bots and NPCs read this table as well as players.
--
-- Optional backup:
--     CREATE TABLE skill_caps_bak_20261214 LIKE skill_caps;
--     INSERT INTO skill_caps_bak_20261214 SELECT * FROM skill_caps;
-- Afterwards restart world and the zones (or #reload skill_caps).
-- =====================================================================

START TRANSACTION;

-- Dual Wield: Warrior, Ranger, Bard, Rogue
UPDATE `skill_caps` SET `cap` = LEAST(245, 210 + (`level` - 50) * 4)
WHERE `skill_id` = 22 AND `class_id` IN (1, 4, 8, 9) AND `level` BETWEEN 51 AND 60;

-- Offense: Paladin, Shadow Knight, Bard
UPDATE `skill_caps` SET `cap` = LEAST(225, 200 + (`level` - 50) * 3)
WHERE `skill_id` = 33 AND `class_id` IN (3, 5, 8) AND `level` BETWEEN 51 AND 60;

-- Parry: Paladin, Shadow Knight
UPDATE `skill_caps` SET `cap` = LEAST(205, 175 + (`level` - 50) * 3)
WHERE `skill_id` = 34 AND `class_id` IN (3, 5) AND `level` BETWEEN 51 AND 60;

-- Piercing: Paladin, Shadow Knight, Bard
UPDATE `skill_caps` SET `cap` = LEAST(225, 200 + (`level` - 50) * 3)
WHERE `skill_id` = 36 AND `class_id` IN (3, 5, 8) AND `level` BETWEEN 51 AND 60;

-- Meditate: Paladin, Ranger, Shadow Knight
UPDATE `skill_caps` SET `cap` = LEAST(226, 185 + (`level` - 50) * 5)
WHERE `skill_id` = 31 AND `class_id` IN (3, 4, 5) AND `level` BETWEEN 51 AND 60;

-- Channeling: Cleric, Druid, Shaman, Necromancer, Wizard, Magician, Enchanter
UPDATE `skill_caps` SET `cap` = LEAST(220, 200 + (`level` - 50) * 2)
WHERE `skill_id` = 13 AND `class_id` IN (2, 6, 10, 11, 12, 13, 14) AND `level` BETWEEN 51 AND 60;

COMMIT;
