-- ===========================================================================
-- Spell data the bots (and players) lost, or never had
--
-- 1. Level caps of charm, mez and fear.  2026_10_25_trilogy_spells_from_spdat
--    copied the client file's max fields; the client has none for these, the
--    cap being the server's business, so every one became 0.  For a charm or a
--    fear that is "no cap" (a level 12 Charm took a level 50 mob); for a mez it
--    was a cap of 0, and no mez landed on anything.  Back to what they were.
-- 2. Divine Intervention and Death Pact.  Same import: the client file holds
--    only a placeholder (CHA +0, STR +6 / +5), so the death save was gone, for
--    player clerics too.  It takes the empty CHA slot; the STR stays, because
--    the client shows it.
-- 3. Cures.  Bots cure between fights if their class's cast chance lets them,
--    and it was 0 for all but bards.  Paladin cures were typed as Dispel, which
--    nothing casts; druids and rangers had none on their lists.
-- 4. Druid skin buffs 24-48 (Skin like Steel, Skin like Diamond) were typed
--    Root, which bots never cast.
--
-- Run AFTER 2026_10_25_trilogy_spells_from_spdat.sql (again, if that is run
-- again).  Re-runnable.  Spells are read into shared memory: restart after it.
-- ===========================================================================

START TRANSACTION;

-- 1. Level caps -------------------------------------------------------------

UPDATE `spells_new` SET `max1` = CASE `id`
	-- mez
	WHEN 187 THEN 55 WHEN 188 THEN 55 WHEN 190 THEN 55 WHEN 292 THEN 55 WHEN 307 THEN 55
	WHEN 549 THEN 55 WHEN 724 THEN 55 WHEN 741 THEN 55 WHEN 986 THEN 55 WHEN 1268 THEN 100
	WHEN 1361 THEN 100 WHEN 1690 THEN 55 WHEN 1691 THEN 57 WHEN 1692 THEN 61 WHEN 1753 THEN 55
	WHEN 1808 THEN 99 WHEN 1813 THEN 55
	-- charm
	WHEN 141 THEN 43 WHEN 142 THEN 49 WHEN 182 THEN 37 WHEN 183 THEN 46 WHEN 184 THEN 51
	WHEN 196 THEN 32 WHEN 197 THEN 46 WHEN 198 THEN 51 WHEN 245 THEN 24 WHEN 260 THEN 33
	WHEN 300 THEN 25 WHEN 725 THEN 37 WHEN 750 THEN 51 WHEN 753 THEN 25 WHEN 841 THEN 99
	WHEN 912 THEN 99 WHEN 923 THEN 99 WHEN 1553 THEN 53 WHEN 1556 THEN 35 WHEN 1624 THEN 53
	WHEN 1705 THEN 53 WHEN 1706 THEN 53 WHEN 1707 THEN 58 WHEN 1817 THEN 49 WHEN 1822 THEN 35
	-- fear
	ELSE 52
END
WHERE `max1` = 0 AND `effectid1` IN (22, 23, 31) AND `id` IN (
	187, 188, 190, 292, 307, 549, 724, 741, 986, 1268, 1361, 1690, 1691, 1692, 1753, 1808, 1813,
	141, 142, 182, 183, 184, 196, 197, 198, 245, 260, 300, 725, 750, 753, 841, 912, 923, 1553, 1556, 1624, 1705, 1706, 1707, 1817, 1822,
	59, 126, 127, 128, 209, 229, 241, 304, 514, 706, 1329, 1527, 1532, 1550, 1756
);

-- 2. Death saves (SE_DeathSave 150: 1 = partial, 2 = full) --------------------

UPDATE `spells_new` SET `effectid1` = 150, `effect_base_value1` = 2
WHERE `id` = 1546 AND `name` = 'Divine Intervention' AND `effectid1` = 10 AND `effect_base_value1` = 0;

UPDATE `spells_new` SET `effectid1` = 150, `effect_base_value1` = 1
WHERE `id` = 1547 AND `name` = 'Death Pact' AND `effectid1` = 10 AND `effect_base_value1` = 0;

-- 3. Cures (spell type 15 of the chance table, 1 << 15 on the lists) ----------
--    Cleric, paladin, ranger, druid, shaman, necromancer; not when Passive (0).

UPDATE `bot_spell_casting_chances` SET
	`nHSND_value` = 100, `pH_value` = 100, `pS_value` = 100, `pHS_value` = 100,
	`pN_value` = 100, `pHN_value` = 100, `pSN_value` = 100, `pHSN_value` = 100,
	`pD_value` = 100, `pHD_value` = 100, `pSD_value` = 100, `pHSD_value` = 100,
	`pND_value` = 100, `pHND_value` = 100, `pSND_value` = 100, `pHSND_value` = 100
WHERE `spell_type_index` = 15 AND `class_id` IN (2, 3, 4, 6, 10, 11) AND `stance_index` > 0;

UPDATE `bot_spells_entries` SET `type` = 32768
WHERE `npc_spells_id` = 3003 AND `spell_id` IN (95, 203, 213) AND `type` = 512;

INSERT INTO `bot_spells_entries` (`npc_spells_id`, `spell_id`, `type`, `minlevel`, `maxlevel`, `manacost`, `recast_delay`, `priority`)
SELECT n.`list`, n.`spell`, 32768, n.`lo`, n.`hi`, -1, -1, 1
FROM (
	          SELECT 3003 AS `list`, 96 AS `spell`, 56 AS `lo`, 255 AS `hi` -- paladin: Counteract Disease
	UNION ALL SELECT 3004, 203, 15, 255 -- ranger: Cure Poison
	UNION ALL SELECT 3006, 203,  5,  28 -- druid: Cure Poison, Cure Disease...
	UNION ALL SELECT 3006, 213,  5,  28
	UNION ALL SELECT 3006,  95, 29, 255 -- ...Counteract Poison, Counteract Disease
	UNION ALL SELECT 3006,  96, 29, 255
) n
WHERE NOT EXISTS (
	SELECT 1 FROM `bot_spells_entries` e WHERE e.`npc_spells_id` = n.`list` AND e.`spell_id` = n.`spell` AND e.`type` = 32768
);

-- 4. Druid skin buffs ---------------------------------------------------------

UPDATE `bot_spells_entries` SET `type` = 8
WHERE `npc_spells_id` = 3006 AND `spell_id` IN (421, 422) AND `type` = 4;

COMMIT;

-- What it left behind: nothing with a 0 in the last column.
SELECT 'charm, mez and fear with a cap'     AS `check`, COUNT(*) AS `rows` FROM `spells_new` WHERE `id` <= 2010 AND `effectid1` IN (22, 23, 31) AND `max1` > 0
UNION ALL SELECT 'death saves',             COUNT(*) FROM `spells_new` WHERE `id` IN (1546, 1547) AND `effectid1` = 150
UNION ALL SELECT 'classes that cure',       COUNT(DISTINCT `class_id`) FROM `bot_spell_casting_chances` WHERE `spell_type_index` = 15 AND `pH_value` = 100
UNION ALL SELECT 'paladin, ranger, druid cures', COUNT(*) FROM `bot_spells_entries` WHERE `npc_spells_id` IN (3003, 3004, 3006) AND `type` = 32768
UNION ALL SELECT 'druid skin buffs 24-48',  COUNT(*) FROM `bot_spells_entries` WHERE `npc_spells_id` = 3006 AND `spell_id` IN (421, 422) AND `type` = 8;
