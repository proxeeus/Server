/*	EQEMu: Everquest Server Emulator
	Copyright (C) 2001-2013 EQEMu Development Team (http://eqemulator.net)

	This program is free software; you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation; version 2 of the License.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY except by those people which sell it, which
	are required to give you total support for your newly bought product;
	without even the implied warranty of MERCHANTABILITY or FITNESS FOR
	A PARTICULAR PURPOSE. See the GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program; if not, write to the Free Software
	Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
*/


#include <iostream>
#include <fstream>
#include <memory>
#include "../common/platform.h"
#include "../common/path_manager.h"
#include "memory_mapped_file_test.h"
#include "ipc_mutex_test.h"
#include "fixed_memory_test.h"
#include "fixed_memory_variable_test.h"
#include "atobool_test.h"
#include "hextoi_32_64_test.h"
#include "string_util_test.h"
#include "data_verification_test.h"
#include "skills_util_test.h"
#include "task_state_test.h"
#include "trilogy_appearance_test.h"
#include "trilogy_cursor_test.h"
#include "trilogy_inspect_test.h"
#include "trilogy_loot_test.h"
#include "boat_deck_test.h"
#include "popup_text_test.h"
#include "guild_war_test.h"
#include "soulmarks_test.h"
#include "spawn_event_catch_up_test.h"
#include "trilogy_motion_test.h"
#include "trilogy_net_test.h"
#include "trilogy_rebind_test.h"

const EQEmuConfig *Config;
EQEmuLogSys       LogSys;
PathManager       path;

// common/spdat.cpp expects every program to define these
const SPDat_Spell_Struct *spells = nullptr;
int32                     SPDAT_RECORDS = -1;

int main()
{
	RegisterExecutablePlatform(ExePlatformClientImport);
	LogSys.LoadLogSettingsDefaults();
	path.LoadPaths();

	auto ConfigLoadResult = EQEmuConfig::LoadConfig();
	Config = EQEmuConfig::get();
	try {
		std::unique_ptr<Test::Output> output(new Test::TextOutput(Test::TextOutput::Verbose));
		Test::Suite                   tests;
		tests.add(new MemoryMappedFileTest());
		tests.add(new IPCMutexTest());
		tests.add(new FixedMemoryHashTest());
		tests.add(new FixedMemoryVariableHashTest());
		tests.add(new atoboolTest());
		tests.add(new hextoi_32_64_Test());
		tests.add(new StringUtilTest());
		tests.add(new DataVerificationTest());
		tests.add(new SkillsUtilsTest());
		tests.add(new TaskStateTest());
		tests.add(new TrilogyAppearanceTest());
		tests.add(new TrilogyCursorTest());
		tests.add(new TrilogyInspectTest());
		tests.add(new TrilogyLootTest());
		tests.add(new TrilogyMotionTest());
		tests.add(new BoatDeckTest());
		tests.add(new PopupTextTest());
		tests.add(new GuildWarTest());
		tests.add(new SoulmarksTest());
		tests.add(new SpawnEventCatchUpTest());
		tests.add(new TrilogyNetTest());
		tests.add(new TrilogyRebindTest());
		tests.run(*output, true);
	}
	catch (std::exception &ex) {
		LogError("Test Failure [{}]", ex.what());
		return -1;
	}
	return 0;
}
