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

	No setviewpos: the demo map's start already has an enemy (zsec_pistol_2)
	about 450 units away, the monsters are spread over the level behind doors
	and scripted triggers (many are spawned hidden), so a teleport would skip
	the scripting that releases them rather than land next to them.
*/
struct MapChoice {
	const char* probe; // a file that is there only with this data
	const char* map;   // what `devmap` is given
};

const MapChoice mapChoices[] = {
	{ "maps/game/demo_mars_city2.map", "game/demo_mars_city2" }, // the demo
	{ "maps/game/delta3.map",          "game/delta3" },          // retail Doom 3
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

const char* PickMap()
{
	for ( const MapChoice& choice : mapChoices ) {
		if ( fileSystem->FindFile( choice.probe, false ) != FIND_NO ) {
			return choice.map;
		}
	}
	return nullptr;
}

void QuickStart_f( const idCmdArgs& args )
{
	Start();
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

	const char* map = PickMap();
	if ( map == nullptr ) {
		common->Warning( "Quick Start: none of its maps is installed (see mapChoices in framework/QuickStart.cpp)" );
		return;
	}

	common->Printf( "Quick Start: devmap %s, then give all\n", map );

	// devmap rather than map: it fires the level's "devmap" trigger (weapons
	// for the demo) and skips the autosave. Both commands go through the
	// command buffer, and devmap loads the level synchronously, so give all
	// runs once the player exists.
	cmdSystem->BufferCommandText( CMD_EXEC_APPEND, va( "devmap %s\n", map ) );
	cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "give all\n" );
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
	}
	wasFocused = ImGui::IsWindowFocused( ImGuiFocusedFlags_AnyWindow );
	ImGui::End();

	if ( !open ) {
		Hide();
	}
}

#else // IMGUI_DISABLE

void Draw() {}

#endif

} // namespace QuickStart
