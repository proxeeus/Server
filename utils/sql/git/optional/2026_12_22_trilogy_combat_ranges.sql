-- Combat animations out to the distance positions go to (600, the Trilogy
-- layer's cull and Range:MobCloseScanDistance), so no swing, spell effect,
-- cast or hit a v29c player can see is left unsent.
--
-- Was: Anims 135, SpellParticles 135, BeginCast 200, DamageMessages 50.
-- DamageMessages also carries the "X hits Y for N" lines for others' hits;
-- the client's own /filter decides whether those print.
--
-- Takes effect on #reloadrules or a zone restart.
UPDATE rule_values SET rule_value = '600' WHERE ruleset_id = 1 AND rule_name IN (
	'Range:Anims',
	'Range:SpellParticles',
	'Range:BeginCast',
	'Range:DamageMessages'
);
