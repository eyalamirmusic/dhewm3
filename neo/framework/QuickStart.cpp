/*
The Quick Start overlay and the `quickstart` command (QuickStart.h).

The panel is a Dear ImGui window, drawn by the same machinery as the dhewm3
settings menu (sys/sys_imgui.cpp), which both the eacp desktop build and the web
build compile and render. Being an ImGui window is also what makes the pointer
usable while it is up: handleMouseGrab (sys/eacp/Input.cpp) releases the grab
whenever an ImGui window is focused in game, and on the web page that same grab
decision is what drives the pointer lock (Module.dhewm3PointerLockWanted). Hiding
the panel simply lets the next frame's grab decision return to what it was.

The hotkey is F8. The stock bindings (default.cfg in the paks) take F1, F2, F3,
F5 (quicksave), F6, F7, F9 (quickload) and F12 (screenshot); dhewm3 binds F10 to
its settings menu; the console is the key under Escape. That leaves F4, F8 and
F11. F11 is out: macOS uses it for Show Desktop and browsers for full screen; F4
is half of Alt+F4 on Windows. F8 is not claimed by the engine, the OS or a
browser page (only by devtools, while they are open and paused in a debugger).
*/

#include "sys/platform.h"
#include "framework/Common.h"
#include "framework/CmdSystem.h"
#include "framework/CVarSystem.h"
#include "framework/FileSystem.h"
#include "framework/KeyInput.h"
#include "framework/Session_local.h"
#include "sys/sys_imgui.h"
#include "sys/eacp/Touch.h"

#include "framework/QuickStart.h"

static idCVar com_quickStartOverlay( "com_quickStartOverlay", "1", CVAR_SYSTEM | CVAR_BOOL | CVAR_ARCHIVE,
	"show the Quick Start panel at the main menu on startup (F8 toggles it at any time)" );

namespace QuickStart {

namespace {

/*
	Which map Quick Start loads, by the data that is installed: the first entry
	whose probe file exists wins. Edit this table to change the choice.

	The demo's game/demo_mars_city2 is the most combat-heavy of its three maps
	(58 monsters, and a "devmap" trigger_relay next to the start that hands over
	the machinegun, shotgun, plasma gun, grenades and ammo). There is no retail
	data on hand to verify the retail entry; game/delta3 is a mid/late map that
	is mostly fighting.

	The demo map's own start is a poor place to begin, though: the player
	arrives by elevator in a basement whose doors are locked for good, and the
	only way on is a ceiling hatch that opens (and lowers its ladder) only once
	zsec_pistol_2 is dead *and* the player then steps into one small trigger
	under it (trigger_once_15, which the zsec's death merely arms). Miss that
	and nothing visible happens - players get stuck there. After the hatch comes
	a crawl through a ventilation shaft whose floor gives way, dropping the
	player into the Manifest Control Office.

	So the demo entry starts the map normally (its info_player_start still runs
	the level's start events - objectives, radio chatter, the "devmap" weapons)
	and then moves the player to where that drop lands, in the office, facing
	its door. Nothing past that point depends on the basement or the vent: none
	of their triggers target anything beyond them. The way on is ordinary doors
	that open as the player walks up, and opening the first one wakes a zsec
	shotgunner behind it. A retail spawn position is not set, for lack of data
	to check one against.
*/
struct MapChoice {
	const char* probe; // a file that is there only with this data
	const char* map;   // what `devmap` is given
	const char* spawn; // `setviewpos` arguments (view x y z, yaw), or nullptr for the map's start
};

const MapChoice mapChoices[] = {
	{ "maps/game/demo_mars_city2.map", "game/demo_mars_city2", "-900 -2110 200 100" }, // the demo
	{ "maps/game/delta3.map",          "game/delta3",          nullptr },              // retail Doom 3
};

const int hotKey = K_F8;

bool hotKeyDown = false;      // to toggle once per press, not on auto-repeat
bool startupDecided = false;  // whether Frame() has made its one startup decision
bool wantFocus = false;       // give the window focus the next time it is drawn
bool wasFocused = false;      // whether an ImGui window had focus when last drawn

bool IsOpen()
{
	return ( D3::ImGuiHooks::GetOpenWindowsMask() & D3::ImGuiHooks::D3_ImGuiWin_QuickStart ) != 0;
}

const MapChoice* PickMap()
{
	for ( const MapChoice& choice : mapChoices ) {
		if ( fileSystem->FindFile( choice.probe, false ) != FIND_NO ) {
			return &choice;
		}
	}
	return nullptr;
}

void QuickStart_f( const idCmdArgs& args )
{
	Start();
}

// `gamedata [choose|demo|base|d3xp]`: the game data row's buttons, for the
// console (and the command line: +gamedata choose).
void GameData_f( const idCmdArgs& args )
{
	const char* what = args.Argc() > 1 ? args.Argv( 1 ) : "";
	idStr whyNot;

	if ( idStr::Icmp( what, "choose" ) == 0 ) {
		if ( Sys_CanChooseGameData( whyNot ) ) {
			Sys_ChooseGameData();
		} else {
			common->Printf( "%s\n", whyNot.c_str() );
		}
	} else if ( what[0] != '\0' && Sys_CanSwitchGameData( what ) ) {
		Sys_SwitchGameData( what );
	} else {
		common->Printf( "Game data: %s\n", Sys_GameDataDescription() );
		common->Printf( "usage: gamedata choose%s%s%s\n",
			Sys_CanSwitchGameData( "demo" ) ? " | demo" : "",
			Sys_CanSwitchGameData( "base" ) ? " | base" : "",
			Sys_CanSwitchGameData( "d3xp" ) ? " | d3xp" : "" );
	}
}

} // anonymous namespace

int HotKey()
{
	return hotKey;
}

void Init()
{
	cmdSystem->AddCommand( "quickstart", QuickStart_f, CMD_FL_SYSTEM,
		"starts a combat-heavy map with all weapons (devmap + give all)" );
	cmdSystem->AddCommand( "gamedata", GameData_f, CMD_FL_SYSTEM,
		"shows the game data, or switches it: choose (your own Doom 3), demo, base, d3xp - restarts" );
}

bool HandleKeyEvent( int key, bool down )
{
	if ( key != hotKey ) {
		return false;
	}

	if ( down && !hotKeyDown ) {
		Toggle();
	}
	hotKeyDown = down;
	return true;
}

void Frame()
{
	if ( startupDecided || !D3::ImGuiHooks::IsImguiEnabled() ) {
		return;
	}

	// Decided once, on the first frame that shows either the main menu or a
	// map: a map first (+map, +quickstart on the command line) means the
	// player already chose where to go, and the panel stays out of the way.
	if ( sessLocal.mapSpawned ) {
		startupDecided = true;
	} else if ( sessLocal.guiActive != nullptr && sessLocal.guiActive == sessLocal.guiMainMenu ) {
		startupDecided = true;
		if ( com_quickStartOverlay.GetBool() ) {
			Show();
		}
	}
}

void Show()
{
	if ( !D3::ImGuiHooks::IsImguiEnabled() ) {
		common->Printf( "Quick Start: the overlay needs Dear ImGui, which is not available; use the `quickstart` command\n" );
		return;
	}
	wantFocus = true;
	D3::ImGuiHooks::OpenWindow( D3::ImGuiHooks::D3_ImGuiWin_QuickStart );
}

void Hide()
{
	wantFocus = false;
	D3::ImGuiHooks::CloseWindow( D3::ImGuiHooks::D3_ImGuiWin_QuickStart );
}

void Toggle()
{
	if ( !IsOpen() ) {
		Show();
	} else if ( sessLocal.GetActiveMenu() == nullptr && !wasFocused ) {
		// Open in game but not focused - the player clicked past it and the
		// pointer went back to mouse look. Bring it back rather than hide it,
		// as F10 does for the settings menu, so the buttons can be clicked.
		wantFocus = true;
	} else {
		Hide();
	}
}

void Start()
{
	Hide();

	const MapChoice* choice = PickMap();
	if ( choice == nullptr ) {
		common->Warning( "Quick Start: none of its maps is installed (see mapChoices in framework/QuickStart.cpp)" );
		return;
	}

	common->Printf( "Quick Start: devmap %s, then give all%s%s\n", choice->map,
		choice->spawn != nullptr ? " and setviewpos " : "", choice->spawn != nullptr ? choice->spawn : "" );

	// devmap rather than map: it fires the level's "devmap" trigger (weapons
	// for the demo) and skips the autosave, which would otherwise record the
	// map's start rather than the spawn below. All of the commands go through
	// the command buffer, and devmap loads the level synchronously, so the rest
	// runs once the player exists and the level's start events have been set
	// off from its info_player_start.
	cmdSystem->BufferCommandText( CMD_EXEC_APPEND, va( "devmap %s\n", choice->map ) );
	cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "give all\n" );
	if ( choice->spawn != nullptr ) {
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, va( "setviewpos %s\n", choice->spawn ) );
	}
}

#ifndef IMGUI_DISABLE

void Draw()
{
	const ImGuiViewport* viewport = ImGui::GetMainViewport();
	const float fontSize = ImGui::GetFontSize();

	// Top centre, clear of the main menu's own buttons.
	ImGui::SetNextWindowPos( ImVec2( viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
	                                 viewport->WorkPos.y + fontSize * 2.0f ),
	                         ImGuiCond_Always, ImVec2( 0.5f, 0.0f ) );
	if ( wantFocus ) {
		ImGui::SetNextWindowFocus();
		wantFocus = false;
	}

	const ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse
		| ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings;

	bool open = true;
	if ( ImGui::Begin( "Quick Start", &open, flags ) ) {
		ImGui::TextUnformatted( "Jump straight into a fight, with every weapon." );
		ImGui::TextDisabled( "%s toggles this panel", idKeyInput::KeyNumToString( hotKey, false ) );
		ImGui::Spacing();

		const ImVec2 buttonSize( fontSize * 8.0f, fontSize * 2.0f );
		if ( ImGui::Button( "Quick Start", buttonSize ) ) {
			open = false;
			Start();
		}
		ImGui::SameLine();
		if ( ImGui::Button( "Hide", buttonSize ) ) {
			open = false;
		}

		ImGui::Spacing();
		ImGui::Separator();
		ImGui::Spacing();
		DrawGameDataRow();
		DrawTouchControlsRow();
	}
	wasFocused = ImGui::IsWindowFocused( ImGuiFocusedFlags_AnyWindow );
	ImGui::End();

	if ( !open ) {
		Hide();
	}
}

void DrawGameDataRow()
{
	ImGui::AlignTextToFramePadding();
	ImGui::Text( "Game data: %s", Sys_GameDataDescription() );

	// Each of these restarts (the desktop app) or reloads the page into its
	// chooser: the data is chosen before the engine starts, never while it runs.
	idStr whyNot;
	if ( Sys_CanChooseGameData( whyNot ) ) {
		ImGui::SameLine();
		if ( ImGui::Button( "Use my Doom 3 files..." ) ) {
			Sys_ChooseGameData();
		}
		if ( ImGui::IsItemHovered() ) {
			ImGui::SetTooltip( "Play the full game from your own copy of Doom 3 (1.3.1, base/pak000-pak008.pk4).\n"
			                   "dhewm3 restarts on it." );
		}
	} else if ( whyNot.Length() > 0 ) {
		ImGui::TextDisabled( "%s", whyNot.c_str() );
	}

	if ( Sys_CanSwitchGameData( "d3xp" ) ) {
		ImGui::SameLine();
		if ( ImGui::Button( "Play Resurrection of Evil" ) ) {
			Sys_SwitchGameData( "d3xp" );
		}
	}
	if ( Sys_CanSwitchGameData( "base" ) ) {
		ImGui::SameLine();
		if ( ImGui::Button( "Play Doom 3" ) ) {
			Sys_SwitchGameData( "base" );
		}
	}
	if ( Sys_CanSwitchGameData( "demo" ) ) {
		ImGui::SameLine();
		if ( ImGui::Button( "Switch to the demo" ) ) {
			Sys_SwitchGameData( "demo" );
		}
	}
}

void DrawTouchControlsRow()
{
	// in_touchControls (sys/eacp/Input.cpp), the same setting as the web page's
	// Touch button: read every frame, so a change made there, here or in the
	// console shows on both at once, and the controls follow it the next frame.
	//
	// On every platform, decided at run time: where nothing draws on-screen
	// controls (a desktop app: no host has attached, sys/eacp/Touch.h) the row
	// is still shown, so the setting is not a mystery, but greyed out and saying
	// why - On would have nothing to show there.
	const bool hostPresent = dhewm3_touch_host_present() != 0;

	const struct {
		const char* label;
		int mode;
	} choices[] = {
		{ "Auto", DHEWM3_TOUCH_CONTROLS_AUTO },
		{ "On", DHEWM3_TOUCH_CONTROLS_ON },
		{ "Off", DHEWM3_TOUCH_CONTROLS_OFF },
	};

	const int current = dhewm3_touch_controls_mode();

	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted( "Touch controls:" );
	ImGui::BeginDisabled( !hostPresent );
	for ( const auto& choice : choices ) {
		ImGui::SameLine();
		if ( ImGui::RadioButton( choice.label, current == choice.mode ) && current != choice.mode ) {
			dhewm3_touch_set_controls_mode( choice.mode );
		}
	}
	ImGui::EndDisabled();
	if ( !hostPresent ) {
		ImGui::SameLine();
		ImGui::TextDisabled( "(none on this platform)" );
	} else if ( current == DHEWM3_TOUCH_CONTROLS_AUTO ) {
		ImGui::SameLine();
		ImGui::TextDisabled( "(%s on this device)",
			( dhewm3_touch_state() & DHEWM3_TOUCH_STATE_WANTED ) != 0 ? "shown" : "hidden" );
	}
}

#else // IMGUI_DISABLE

void Draw() {}
void DrawGameDataRow() {}
void DrawTouchControlsRow() {}

#endif

} // namespace QuickStart
