-- =====================================================================
-- Class mechanics as in August 2001: rules, disciplines, Harm Touch, pets.
--
-- Goes with the code of the same pull request.  The code works without this
-- file, but the values below only change once it has been run.
--
-- Sources: the v29c client (eqgame.exe) where it has the value, else the
-- Project 1999 wiki.  Every statement sets an absolute value and is guarded on
-- the name, so running it twice changes nothing.
--
-- Run it AFTER the new server build is installed.  On an older build the pet
-- levels would be drawn by NPC::LevelScale, which adds far too much health.
--
-- Optional backup:
--     CREATE TABLE npc_types_bak_20261215 AS SELECT * FROM npc_types WHERE id BETWEEN 500 AND 641;
--     CREATE TABLE spells_new_bak_20261215 AS SELECT * FROM spells_new WHERE id IN (88, 4500, 4520, 4585, 4586);
--
-- Spells live in shared memory: afterwards restart the whole server (world
-- runs shared_memory), or on the Docker setup run ./eqctl shared-memory.
-- =====================================================================

START TRANSACTION;

-- Rules ---------------------------------------------------------------

-- Warriors go berserk below 40% health (and stop at 45%, unchanged)
UPDATE `rule_values` SET `rule_value` = '40' WHERE `rule_name` = 'Combat:BerserkerFrenzyStart' AND `rule_value` = '35';

-- Warrior kicks can stun from level 55
UPDATE `rule_values` SET `rule_value` = '55' WHERE `rule_name` = 'Combat:PCKickStunLevel' AND `rule_value` = '56';

-- No class bonus on heals: the client has none, and the wiki's Greater Healing is the spell's 300
UPDATE `rule_values` SET `rule_value` = '0' WHERE `rule_name` = 'Spells:ClericInnateHealFocus' AND `rule_value` = '5';

-- Harm Touch ----------------------------------------------------------

-- Hard to resist (wiki: magic -200).  25 made it easier to resist than a normal spell.
UPDATE `spells_new` SET `ResistDiff` = -200 WHERE `id` = 88 AND `name` = 'Harm Touch';

-- Unholy Aura: +50%, for the next Harm Touch only (eqgame.exe 0x420505: x6/4, then it clears itself).
-- field175 = 7: the hit is used up by the spell it improves.
UPDATE `spells_new` SET `effect_base_value1` = 50, `numhits` = 1, `field175` = 7
WHERE `id` = 4520 AND `name` = 'Unholy Aura Discipline';

-- Disciplines ---------------------------------------------------------

-- Lengths since the January 2001 patch, in ticks of 6 seconds
UPDATE `spells_new` SET `buffduration` = 50 WHERE `id` = 4585 AND `name` = 'Resistant Discipline'; -- 5 min
UPDATE `spells_new` SET `buffduration` = 50 WHERE `id` = 4500 AND `name` = 'Holyforge Discipline'; -- 5 min
UPDATE `spells_new` SET `buffduration` = 40 WHERE `id` = 4586 AND `name` = 'Puretone Discipline';  -- 4 min

-- Pets ----------------------------------------------------------------

-- A pet's level is now drawn from level..maxlevel when it is summoned (RollPetLevel in
-- zone/pets.cpp).  hp, mindmg and maxdmg are those of the lowest level; each level above adds
-- `scalerate` health, 2 maximum and 1 minimum damage.  From the wiki's pet tables.
UPDATE `npc_types` SET `level` = 1, `maxlevel` = 2, `hp` = 25, `scalerate` = 10, `mindmg` = 1, `maxdmg` = 7 WHERE `id` = 500 AND `name` = 'Animation1'; -- Pendril's Animation: 25..35 hp, hits 9 (was 23, 5)
UPDATE `npc_types` SET `level` = 3, `maxlevel` = 5, `hp` = 75, `scalerate` = 12, `mindmg` = 1, `maxdmg` = 8 WHERE `id` = 501 AND `name` = 'Animation2'; -- Juli's Animation: 75..99 hp, hits 12 (was 77, 7)
UPDATE `npc_types` SET `level` = 7, `maxlevel` = 9, `hp` = 180, `scalerate` = 20, `mindmg` = 1, `maxdmg` = 10 WHERE `id` = 502 AND `name` = 'Animation3'; -- Mircyl's Animation: 180..220 hp, hits 14 (was 186, 10)
UPDATE `npc_types` SET `level` = 9, `maxlevel` = 12, `hp` = 200, `scalerate` = 33, `mindmg` = 2, `maxdmg` = 11 WHERE `id` = 503 AND `name` = 'Animation4'; -- Kilan's Animation: 200..299 hp, hits 17 (was 266, 13)
UPDATE `npc_types` SET `level` = 12, `maxlevel` = 16, `hp` = 280, `scalerate` = 18, `mindmg` = 5, `maxdmg` = 12 WHERE `id` = 504 AND `name` = 'Animation5'; -- Shalee's Animation: 280..352 hp, hits 20 (was 389, 14)
UPDATE `npc_types` SET `level` = 16, `maxlevel` = 20, `hp` = 325, `scalerate` = 31, `mindmg` = 6, `maxdmg` = 14 WHERE `id` = 505 AND `name` = 'Animation6'; -- Sisna's Animation: 325..449 hp, hits 22 (was 545, 18)
UPDATE `npc_types` SET `level` = 19, `maxlevel` = 23, `hp` = 450, `scalerate` = 62, `mindmg` = 10, `maxdmg` = 18 WHERE `id` = 506 AND `name` = 'Animation7'; -- Sagar's Animation: 450..698 hp, hits 26 (was 711, 23)
UPDATE `npc_types` SET `level` = 22, `maxlevel` = 26, `hp` = 675, `scalerate` = 44, `mindmg` = 13, `maxdmg` = 20 WHERE `id` = 507 AND `name` = 'Animation8'; -- Uleen's Animation: 675..851 hp, hits 28 (was 600, 28)
UPDATE `npc_types` SET `level` = 25, `maxlevel` = 29, `hp` = 800, `scalerate` = 50, `mindmg` = 18, `maxdmg` = 26 WHERE `id` = 508 AND `name` = 'Animation9'; -- Boltran's Animation: 800..1000 hp, hits 34 (was 750, 33)
UPDATE `npc_types` SET `level` = 29, `maxlevel` = 33, `hp` = 1100, `scalerate` = 50, `mindmg` = 22, `maxdmg` = 32 WHERE `id` = 509 AND `name` = 'Animation10'; -- Aanya's Animation: 1100..1300 hp, hits 40 (was 900, 36)
UPDATE `npc_types` SET `level` = 33, `maxlevel` = 37, `hp` = 1300, `scalerate` = 50, `mindmg` = 28, `maxdmg` = 40 WHERE `id` = 510 AND `name` = 'Animation11'; -- Yegoreff's Animation: 1300..1500 hp, hits 48 (was 1611, 44)
UPDATE `npc_types` SET `level` = 37, `maxlevel` = 41, `hp` = 1800, `scalerate` = 50, `mindmg` = 33, `maxdmg` = 45 WHERE `id` = 511 AND `name` = 'Animation12'; -- Kintaz's Animation: 1800..2000 hp, hits 53 (was 2136, 50)
UPDATE `npc_types` SET `level` = 44, `maxlevel` = 48, `hp` = 2900, `scalerate` = 75, `mindmg` = 35, `maxdmg` = 48 WHERE `id` = 512 AND `name` = 'Animation13'; -- Zumaik's Animation: 2900..3200 hp, hits 56 (was 3510, 53)
UPDATE `npc_types` SET `level` = 25, `maxlevel` = 29, `hp` = 900, `scalerate` = 50, `mindmg` = 8, `maxdmg` = 26 WHERE `id` = 541 AND `name` = 'MonsterSum1'; -- Monster Summoning I: 900..1100 hp, hits 34 (was 1200, 34)
UPDATE `npc_types` SET `level` = 37, `maxlevel` = 41, `hp` = 2500, `scalerate` = 75, `mindmg` = 20, `maxdmg` = 48 WHERE `id` = 542 AND `name` = 'MonsterSum2'; -- Monster Summoning II: 2500..2800 hp, hits 56 (was 3510, 56)
UPDATE `npc_types` SET `level` = 44, `maxlevel` = 48, `hp` = 3200, `scalerate` = 62, `mindmg` = 22, `maxdmg` = 52 WHERE `id` = 543 AND `name` = 'MonsterSum3'; -- Monster Summoning III: 3200..3448 hp, hits 60 (was 13654, 60)
UPDATE `npc_types` SET `level` = 22, `maxlevel` = 26, `hp` = 700, `scalerate` = 38, `mindmg` = 14, `maxdmg` = 22 WHERE `id` = 545 AND `name` = 'SpiritWolf224'; -- Companion Spirit: 700..852 hp, hits 30 (was 740, 26)
UPDATE `npc_types` SET `level` = 24, `maxlevel` = 28, `hp` = 750, `scalerate` = 38, `mindmg` = 19, `maxdmg` = 27 WHERE `id` = 546 AND `name` = 'SpiritWolf227'; -- Vigilant Spirit: 750..902 hp, hits 35 (was 800, 31)
UPDATE `npc_types` SET `level` = 28, `maxlevel` = 32, `hp` = 1000, `scalerate` = 50, `mindmg` = 25, `maxdmg` = 35 WHERE `id` = 547 AND `name` = 'SpiritWolf230'; -- Guardian Spirit: 1000..1200 hp, hits 43 (was 880, 39)
UPDATE `npc_types` SET `level` = 32, `maxlevel` = 36, `hp` = 1600, `scalerate` = 50, `mindmg` = 31, `maxdmg` = 43 WHERE `id` = 548 AND `name` = 'SpiritWolf234'; -- Frenzied Spirit: 1600..1800 hp, hits 51 (was 2096, 47)
UPDATE `npc_types` SET `level` = 4, `maxlevel` = 6, `hp` = 65, `scalerate` = 5, `mindmg` = 3, `maxdmg` = 8 WHERE `id` = 552 AND `name` = 'SumAirR2'; -- Elementalkin: Air: 65..75 hp, hits 12 (was 142, 12)
UPDATE `npc_types` SET `level` = 6, `maxlevel` = 9, `hp` = 160, `scalerate` = 5, `mindmg` = 4, `maxdmg` = 10 WHERE `id` = 553 AND `name` = 'SumAirR3'; -- Elementaling: Air: 160..175 hp, hits 16 (was 204, 16)
UPDATE `npc_types` SET `level` = 10, `maxlevel` = 13, `hp` = 175, `scalerate` = 25, `mindmg` = 6, `maxdmg` = 12 WHERE `id` = 554 AND `name` = 'SumAirR4'; -- Elemental: Air: 175..250 hp, hits 18 (was 280, 18)
UPDATE `npc_types` SET `level` = 13, `maxlevel` = 17, `hp` = 250, `scalerate` = 28, `mindmg` = 6, `maxdmg` = 12 WHERE `id` = 555 AND `name` = 'SumAirR5'; -- Minor Summoning: Air: 250..362 hp, hits 20 (was 389, 20)
UPDATE `npc_types` SET `level` = 16, `maxlevel` = 20, `hp` = 325, `scalerate` = 30, `mindmg` = 8, `maxdmg` = 14 WHERE `id` = 556 AND `name` = 'SumAirR6'; -- Lesser Summoning: Air: 325..445 hp, hits 22 (was 545, 22)
UPDATE `npc_types` SET `level` = 19, `maxlevel` = 23, `hp` = 425, `scalerate` = 29, `mindmg` = 10, `maxdmg` = 18 WHERE `id` = 557 AND `name` = 'SumAirR7'; -- Summoning: Air: 425..541 hp, hits 26 (was 660, 26)
UPDATE `npc_types` SET `level` = 22, `maxlevel` = 26, `hp` = 525, `scalerate` = 44, `mindmg` = 12, `maxdmg` = 20 WHERE `id` = 558 AND `name` = 'SumAirR8'; -- Greater Summoning: Air: 525..701 hp, hits 28 (was 810, 28)
UPDATE `npc_types` SET `level` = 25, `maxlevel` = 29, `hp` = 675, `scalerate` = 31, `mindmg` = 15, `maxdmg` = 26 WHERE `id` = 559 AND `name` = 'SumAirR9'; -- Minor Conjuration: Air: 675..799 hp, hits 34 (was 800, 34)
UPDATE `npc_types` SET `level` = 29, `maxlevel` = 33, `hp` = 800, `scalerate` = 40, `mindmg` = 18, `maxdmg` = 32 WHERE `id` = 560 AND `name` = 'SumAirR10'; -- Lesser Conjuration: Air: 800..960 hp, hits 40 (was 1015, 40)
UPDATE `npc_types` SET `level` = 33, `maxlevel` = 37, `hp` = 960, `scalerate` = 41, `mindmg` = 23, `maxdmg` = 40 WHERE `id` = 561 AND `name` = 'SumAirR11'; -- Conjuration: Air: 960..1124 hp, hits 48 (was 2136, 48)
UPDATE `npc_types` SET `level` = 37, `maxlevel` = 41, `hp` = 2200, `scalerate` = 50, `mindmg` = 26, `maxdmg` = 48 WHERE `id` = 562 AND `name` = 'SumAirR12'; -- Greater Conjuration: Air: 2200..2400 hp, hits 56 (was 3510, 56)
UPDATE `npc_types` SET `level` = 41, `maxlevel` = 45, `hp` = 1800, `scalerate` = 75, `mindmg` = 28, `maxdmg` = 48 WHERE `id` = 563 AND `name` = 'SumAirR13'; -- Vocarate: Air: 1800..2100 hp, hits 56 (was 5908, 56)
UPDATE `npc_types` SET `level` = 44, `maxlevel` = 48, `hp` = 2400, `scalerate` = 50, `mindmg` = 30, `maxdmg` = 50 WHERE `id` = 564 AND `name` = 'SumAirR14'; -- Greater Vocaration: Air: 2400..2600 hp, hits 58 (was 13654, 68)
UPDATE `npc_types` SET `level` = 4, `maxlevel` = 6, `hp` = 85, `scalerate` = 5, `mindmg` = 3, `maxdmg` = 8 WHERE `id` = 567 AND `name` = 'SumEarthR2'; -- Elementalkin: Earth: 85..95 hp, hits 12 (was 142, 12)
UPDATE `npc_types` SET `level` = 6, `maxlevel` = 9, `hp` = 235, `scalerate` = 13, `mindmg` = 4, `maxdmg` = 10 WHERE `id` = 568 AND `name` = 'SumEarthR3'; -- Elementaling: Earth: 235..274 hp, hits 16 (was 204, 16)
UPDATE `npc_types` SET `level` = 10, `maxlevel` = 13, `hp` = 290, `scalerate` = 37, `mindmg` = 6, `maxdmg` = 12 WHERE `id` = 569 AND `name` = 'SumEarthR4'; -- Elemental: Earth: 290..401 hp, hits 18 (was 280, 18)
UPDATE `npc_types` SET `level` = 13, `maxlevel` = 17, `hp` = 400, `scalerate` = 38, `mindmg` = 6, `maxdmg` = 12 WHERE `id` = 570 AND `name` = 'SumEarthR5'; -- Minor Summoning: Earth: 400..552 hp, hits 20 (was 389, 20)
UPDATE `npc_types` SET `level` = 16, `maxlevel` = 20, `hp` = 525, `scalerate` = 35, `mindmg` = 8, `maxdmg` = 14 WHERE `id` = 571 AND `name` = 'SumEarthR6'; -- Lesser Summoning: Earth: 525..665 hp, hits 22 (was 545, 22)
UPDATE `npc_types` SET `level` = 19, `maxlevel` = 23, `hp` = 650, `scalerate` = 42, `mindmg` = 10, `maxdmg` = 18 WHERE `id` = 572 AND `name` = 'SumEarthR7'; -- Summoning: Earth: 650..818 hp, hits 26 (was 660, 26)
UPDATE `npc_types` SET `level` = 22, `maxlevel` = 26, `hp` = 800, `scalerate` = 50, `mindmg` = 12, `maxdmg` = 20 WHERE `id` = 573 AND `name` = 'SumEarthR8'; -- Greater Summoning: Earth: 800..1000 hp, hits 28 (was 810, 28)
UPDATE `npc_types` SET `level` = 25, `maxlevel` = 29, `hp` = 950, `scalerate` = 50, `mindmg` = 15, `maxdmg` = 26 WHERE `id` = 574 AND `name` = 'SumEarthR9'; -- Minor Conjuration: Earth: 950..1150 hp, hits 34 (was 1150, 34)
UPDATE `npc_types` SET `level` = 29, `maxlevel` = 33, `hp` = 1150, `scalerate` = 75, `mindmg` = 18, `maxdmg` = 32 WHERE `id` = 575 AND `name` = 'SumEarthR10'; -- Lesser Conjuration: Earth: 1150..1450 hp, hits 40 (was 1450, 40)
UPDATE `npc_types` SET `level` = 33, `maxlevel` = 37, `hp` = 1450, `scalerate` = 56, `mindmg` = 23, `maxdmg` = 40 WHERE `id` = 576 AND `name` = 'SumEarthR11'; -- Conjuration: Earth: 1450..1674 hp, hits 48 (was 2136, 48)
UPDATE `npc_types` SET `level` = 37, `maxlevel` = 41, `hp` = 2600, `scalerate` = 75, `mindmg` = 26, `maxdmg` = 48 WHERE `id` = 577 AND `name` = 'SumEarthR12'; -- Greater Conjuration: Earth: 2600..2900 hp, hits 56 (was 3510, 56)
UPDATE `npc_types` SET `level` = 41, `maxlevel` = 45, `hp` = 2500, `scalerate` = 75, `mindmg` = 30, `maxdmg` = 50 WHERE `id` = 578 AND `name` = 'SumEarthR13'; -- Vocarate: Earth: 2500..2800 hp, hits 58 (was 5908, 58)
UPDATE `npc_types` SET `level` = 44, `maxlevel` = 48, `hp` = 3000, `scalerate` = 50, `mindmg` = 32, `maxdmg` = 52 WHERE `id` = 579 AND `name` = 'SumEarthR14'; -- Greater Vocaration: Earth: 3000..3200 hp, hits 60 (was 13654, 70)
UPDATE `npc_types` SET `level` = 4, `maxlevel` = 6, `hp` = 37, `scalerate` = 5, `mindmg` = 3, `maxdmg` = 8 WHERE `id` = 582 AND `name` = 'SumFireR2'; -- Elementalkin: Fire: 37..47 hp, hits 12 (was 142, 12)
UPDATE `npc_types` SET `level` = 6, `maxlevel` = 9, `hp` = 113, `scalerate` = 5, `mindmg` = 4, `maxdmg` = 10 WHERE `id` = 583 AND `name` = 'SumFireR3'; -- Elementaling: Fire: 113..128 hp, hits 16 (was 204, 16)
UPDATE `npc_types` SET `level` = 10, `maxlevel` = 13, `hp` = 130, `scalerate` = 18, `mindmg` = 6, `maxdmg` = 12 WHERE `id` = 584 AND `name` = 'SumFireR4'; -- Elemental: Fire: 130..184 hp, hits 18 (was 280, 18)
UPDATE `npc_types` SET `level` = 13, `maxlevel` = 17, `hp` = 185, `scalerate` = 22, `mindmg` = 6, `maxdmg` = 12 WHERE `id` = 585 AND `name` = 'SumFireR5'; -- Minor Summoning: Fire: 185..273 hp, hits 20 (was 389, 20)
UPDATE `npc_types` SET `level` = 16, `maxlevel` = 20, `hp` = 250, `scalerate` = 25, `mindmg` = 8, `maxdmg` = 14 WHERE `id` = 586 AND `name` = 'SumFireR6'; -- Lesser Summoning: Fire: 250..350 hp, hits 22 (was 545, 22)
UPDATE `npc_types` SET `level` = 19, `maxlevel` = 23, `hp` = 325, `scalerate` = 22, `mindmg` = 8, `maxdmg` = 15 WHERE `id` = 587 AND `name` = 'SumFireR7'; -- Summoning: Fire: 325..413 hp, hits 23 (was 660, 26)
UPDATE `npc_types` SET `level` = 22, `maxlevel` = 26, `hp` = 390, `scalerate` = 30, `mindmg` = 12, `maxdmg` = 20 WHERE `id` = 588 AND `name` = 'SumFireR8'; -- Greater Summoning: Fire: 390..510 hp, hits 28 (was 810, 28)
UPDATE `npc_types` SET `level` = 25, `maxlevel` = 29, `hp` = 500, `scalerate` = 19, `mindmg` = 15, `maxdmg` = 26 WHERE `id` = 589 AND `name` = 'SumFireR9'; -- Minor Conjuration: Fire: 500..576 hp, hits 34 (was 575, 34)
UPDATE `npc_types` SET `level` = 29, `maxlevel` = 33, `hp` = 575, `scalerate` = 46, `mindmg` = 18, `maxdmg` = 32 WHERE `id` = 590 AND `name` = 'SumFireR10'; -- Lesser Conjuration: Fire: 575..759 hp, hits 40 (was 725, 40)
UPDATE `npc_types` SET `level` = 33, `maxlevel` = 37, `hp` = 760, `scalerate` = 30, `mindmg` = 23, `maxdmg` = 40 WHERE `id` = 591 AND `name` = 'SumFireR11'; -- Conjuration: Fire: 760..880 hp, hits 48 (was 2136, 48)
UPDATE `npc_types` SET `level` = 37, `maxlevel` = 41, `hp` = 1550, `scalerate` = 50, `mindmg` = 26, `maxdmg` = 48 WHERE `id` = 592 AND `name` = 'SumFireR12'; -- Greater Conjuration: Fire: 1550..1750 hp, hits 56 (was 3510, 56)
UPDATE `npc_types` SET `level` = 41, `maxlevel` = 45, `hp` = 1400, `scalerate` = 50, `mindmg` = 12, `maxdmg` = 28 WHERE `id` = 593 AND `name` = 'SumFireR13'; -- Vocarate: Fire: 1400..1600 hp, hits 36 (was 5908, 36)
UPDATE `npc_types` SET `level` = 44, `maxlevel` = 48, `hp` = 1600, `scalerate` = 50, `mindmg` = 15, `maxdmg` = 40 WHERE `id` = 594 AND `name` = 'SumFireR14'; -- Greater Vocaration: Fire: 1600..1800 hp, hits 48 (was 13654, 48)
UPDATE `npc_types` SET `level` = 4, `maxlevel` = 6, `hp` = 62, `scalerate` = 5, `mindmg` = 3, `maxdmg` = 8 WHERE `id` = 599 AND `name` = 'SumWaterR2'; -- Elementalkin: Water: 62..72 hp, hits 12 (was 142, 12)
UPDATE `npc_types` SET `level` = 6, `maxlevel` = 9, `hp` = 180, `scalerate` = 7, `mindmg` = 4, `maxdmg` = 10 WHERE `id` = 600 AND `name` = 'SumWaterR3'; -- Elementaling: Water: 180..201 hp, hits 16 (was 204, 16)
UPDATE `npc_types` SET `level` = 10, `maxlevel` = 13, `hp` = 200, `scalerate` = 33, `mindmg` = 6, `maxdmg` = 12 WHERE `id` = 601 AND `name` = 'SumWaterR4'; -- Elemental: Water: 200..299 hp, hits 18 (was 280, 18)
UPDATE `npc_types` SET `level` = 13, `maxlevel` = 17, `hp` = 300, `scalerate` = 38, `mindmg` = 6, `maxdmg` = 12 WHERE `id` = 602 AND `name` = 'SumWaterR5'; -- Minor Summoning: Water: 300..452 hp, hits 20 (was 389, 20)
UPDATE `npc_types` SET `level` = 16, `maxlevel` = 20, `hp` = 400, `scalerate` = 35, `mindmg` = 8, `maxdmg` = 14 WHERE `id` = 603 AND `name` = 'SumWaterR6'; -- Lesser Summoning: Water: 400..540 hp, hits 22 (was 545, 22)
UPDATE `npc_types` SET `level` = 19, `maxlevel` = 23, `hp` = 525, `scalerate` = 38, `mindmg` = 10, `maxdmg` = 18 WHERE `id` = 604 AND `name` = 'SumWaterR7'; -- Summoning: Water: 525..677 hp, hits 26 (was 660, 26)
UPDATE `npc_types` SET `level` = 22, `maxlevel` = 26, `hp` = 650, `scalerate` = 38, `mindmg` = 12, `maxdmg` = 20 WHERE `id` = 605 AND `name` = 'SumWaterR8'; -- Greater Summoning: Water: 650..802 hp, hits 28 (was 810, 28)
UPDATE `npc_types` SET `level` = 25, `maxlevel` = 29, `hp` = 775, `scalerate` = 36, `mindmg` = 15, `maxdmg` = 26 WHERE `id` = 606 AND `name` = 'SumWaterR9'; -- Minor Conjuration: Water: 775..919 hp, hits 34 (was 920, 34)
UPDATE `npc_types` SET `level` = 29, `maxlevel` = 33, `hp` = 920, `scalerate` = 70, `mindmg` = 18, `maxdmg` = 32 WHERE `id` = 607 AND `name` = 'SumWaterR10'; -- Lesser Conjuration: Water: 920..1200 hp, hits 40 (was 1160, 40)
UPDATE `npc_types` SET `level` = 33, `maxlevel` = 37, `hp` = 1200, `scalerate` = 38, `mindmg` = 23, `maxdmg` = 40 WHERE `id` = 608 AND `name` = 'SumWaterR11'; -- Conjuration: Water: 1200..1352 hp, hits 48 (was 2136, 48)
UPDATE `npc_types` SET `level` = 37, `maxlevel` = 41, `hp` = 2350, `scalerate` = 62, `mindmg` = 26, `maxdmg` = 48 WHERE `id` = 609 AND `name` = 'SumWaterR12'; -- Greater Conjuration: Water: 2350..2598 hp, hits 56 (was 3510, 56)
UPDATE `npc_types` SET `level` = 41, `maxlevel` = 45, `hp` = 2050, `scalerate` = 75, `mindmg` = 28, `maxdmg` = 48 WHERE `id` = 610 AND `name` = 'SumWaterR13'; -- Vocarate: Water: 2050..2350 hp, hits 56 (was 5908, 56)
UPDATE `npc_types` SET `level` = 44, `maxlevel` = 48, `hp` = 2300, `scalerate` = 50, `mindmg` = 30, `maxdmg` = 50 WHERE `id` = 611 AND `name` = 'SumWaterR14'; -- Greater Vocaration: Water: 2300..2500 hp, hits 58 (was 13654, 68)
UPDATE `npc_types` SET `level` = 1, `maxlevel` = 2, `hp` = 20, `scalerate` = 10, `mindmg` = 4, `maxdmg` = 8 WHERE `id` = 614 AND `name` = 'skel_pet_1_'; -- Cavorting Bones: 20..30 hp, hits 10 (was 30, 10)
UPDATE `npc_types` SET `level` = 3, `maxlevel` = 5, `hp` = 70, `scalerate` = 10, `mindmg` = 4, `maxdmg` = 8 WHERE `id` = 615 AND `name` = 'skel_pet_5_'; -- Leering Corpse: 70..90 hp, hits 12 (was 103, 12)
UPDATE `npc_types` SET `level` = 7, `maxlevel` = 9, `hp` = 180, `scalerate` = 10, `mindmg` = 9, `maxdmg` = 10 WHERE `id` = 616 AND `name` = 'skel_pet_9_'; -- Bone Walk: 180..200 hp, hits 14 (was 204, 14)
UPDATE `npc_types` SET `level` = 7, `maxlevel` = 11, `hp` = 180, `scalerate` = 5, `mindmg` = 5, `maxdmg` = 8 WHERE `id` = 617 AND `name` = 'skel_pet_11_'; -- Convoke Shadow: 180..200 hp, hits 16 (was 266, 16)
UPDATE `npc_types` SET `level` = 12, `maxlevel` = 16, `hp` = 260, `scalerate` = 10, `mindmg` = 8, `maxdmg` = 12 WHERE `id` = 618 AND `name` = 'skel_pet_16_'; -- Restless Bones: 260..300 hp, hits 20 (was 300, 20)
UPDATE `npc_types` SET `level` = 15, `maxlevel` = 19, `hp` = 325, `scalerate` = 12, `mindmg` = 10, `maxdmg` = 14 WHERE `id` = 619 AND `name` = 'skel_pet_19_'; -- Animate Dead: 325..373 hp, hits 22 (was 598, 22)
UPDATE `npc_types` SET `level` = 18, `maxlevel` = 22, `hp` = 650, `scalerate` = 12, `mindmg` = 12, `maxdmg` = 18 WHERE `id` = 620 AND `name` = 'skel_pet_22_'; -- Haunting Corpse: 650..698 hp, hits 26 (was 711, 26)
UPDATE `npc_types` SET `level` = 21, `maxlevel` = 25, `hp` = 675, `scalerate` = 25, `mindmg` = 14, `maxdmg` = 20 WHERE `id` = 621 AND `name` = 'skel_pet_25_'; -- Summon Dead: 675..775 hp, hits 28 (was 810, 28)
UPDATE `npc_types` SET `level` = 25, `maxlevel` = 29, `hp` = 750, `scalerate` = 25, `mindmg` = 16, `maxdmg` = 24 WHERE `id` = 622 AND `name` = 'skel_pet_29_'; -- Invoke Shadow: 750..850 hp, hits 32 (was 850, 32)
UPDATE `npc_types` SET `level` = 29, `maxlevel` = 33, `hp` = 800, `scalerate` = 50, `mindmg` = 22, `maxdmg` = 31 WHERE `id` = 623 AND `name` = 'skel_pet_33_'; -- Malignant Dead: 800..1000 hp, hits 39 (was 1000, 39)
UPDATE `npc_types` SET `level` = 33, `maxlevel` = 37, `hp` = 1100, `scalerate` = 75, `mindmg` = 28, `maxdmg` = 39 WHERE `id` = 624 AND `name` = 'skel_pet_37_'; -- Cackling Bones: 1100..1400 hp, hits 47 (was 2136, 47)
UPDATE `npc_types` SET `level` = 37, `maxlevel` = 41, `hp` = 1900, `scalerate` = 100, `mindmg` = 34, `maxdmg` = 47 WHERE `id` = 625 AND `name` = 'skel_pet_41_'; -- Invoke Death: 1900..2300 hp, hits 55 (was 3510, 55)
UPDATE `npc_types` SET `level` = 40, `maxlevel` = 44, `hp` = 1200, `scalerate` = 50, `mindmg` = 35, `maxdmg` = 48 WHERE `id` = 626 AND `name` = 'skel_pet_43_'; -- Minion of Shadows: 1200..1400 hp, hits 56 (was 5129, 57)
UPDATE `npc_types` SET `level` = 40, `maxlevel` = 44, `hp` = 1400, `scalerate` = 75, `mindmg` = 37, `maxdmg` = 51 WHERE `id` = 627 AND `name` = 'skel_pet_44_'; -- Servant of Bones: 1400..1700 hp, hits 59 (was 5703, 59)
UPDATE `npc_types` SET `level` = 43, `maxlevel` = 47, `hp` = 2700, `scalerate` = 0, `mindmg` = 39, `maxdmg` = 53 WHERE `id` = 628 AND `name` = 'skel_pet_47_'; -- Emissary of Thule: 2700..2700 hp, hits 61 (was 11960, 69)

-- Spirit of the Howler: the wiki only knows the highest level, so no range
UPDATE `npc_types` SET `level` = 39, `hp` = 2050, `maxdmg` = 52 WHERE `id` = 549 AND `name` = 'SpiritWolf237';

COMMIT;
