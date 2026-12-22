-- Enchanter bots (spell list 3014): Clarity II stays the mana buff at 59 and 60.
--
-- The list swapped it at 59 for Gift of Pure Thought, the group version: 300
-- mana for the same 11 a tick, on the enchanter's own group only. Clarity II is
-- 115 mana, on anyone.
--
-- Clarity II now also comes first, with Shield of the Magi, ahead of Rune V and
-- Gift of Brilliance (450 mana for +150 mana and 2 a tick; it stacks with
-- Clarity II). Gift of Pure Thought stays on the list, behind it.
--
-- In a group or raid the tactics hand Clarity out themselves
-- (Bot::TacticsManaBuffs); this is for the ordinary buffing.
--
-- Safe to run twice. Read when a zone starts.
-- Undo: UPDATE bot_spells_entries SET maxlevel = 58, priority = 5
--       WHERE npc_spells_id = 3014 AND spell_id = 1693;

UPDATE `bot_spells_entries`
SET `maxlevel` = 255, `priority` = 1
WHERE `npc_spells_id` = 3014 AND `spell_id` = 1693;
