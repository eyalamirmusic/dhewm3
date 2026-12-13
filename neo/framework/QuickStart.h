/*
The Quick Start overlay: a small ImGui panel over the main menu (and, on its
hotkey, over anything else) with two buttons - "Quick Start", which drops the
player into a combat-heavy map with every weapon, and "Hide".

The same action is the `quickstart` console command, so `+quickstart` on the
command line (or ?arg=%2Bquickstart on the web page) starts straight into it.

Everything lives in QuickStart.cpp; the hooks elsewhere are one line each:
  - idSessionLocal::Init registers the command (QuickStart::Init),
  - idEventLoop::ProcessEvent offers every key to QuickStart::HandleKeyEvent
    before anything else sees it (console, menus, bindings),
  - idUsercmdGenLocal::Key ignores the hotkey, so the game's polled key path
    cannot act on it either,
  - D3::ImGuiHooks::NewFrame calls QuickStart::Frame every frame and draws the
    panel while its window bit (D3_ImGuiWin_QuickStart) is set.
*/

#ifndef NEO_FRAMEWORK_QUICKSTART_H_
#define NEO_FRAMEWORK_QUICKSTART_H_

namespace QuickStart {

// The key that toggles the panel (a keyNum_t). F8: see QuickStart.cpp.
int HotKey();

// Registers the `quickstart` command and the cvar.
void Init();

// Every SE_KEY event, before the console, the menus and the key bindings get it.
// Returns true if the event was the hotkey, which is then consumed, press and
// release alike, so neither a binding nor the game ever sees it.
bool HandleKeyEvent( int key, bool down );

// Once a frame from D3::ImGuiHooks::NewFrame, whether or not any ImGui window is
// open: decides, once, whether to show the panel at the startup main menu.
void Frame();

// Draws the panel; called from D3::ImGuiHooks::NewFrame while it is open.
void Draw();

void Show();
void Hide();
void Toggle();

// Picks the map for the available data and starts it like `devmap`, then
// `give all`, and hides the panel.
void Start();

// The "Game data: Doom 3 demo [Use my Doom 3 files...]" row (Sys_GameData* in
// sys/sys_public.h): in this panel and in the settings menu's Game Options
// tab. Inside an ImGui window, while ImGui is drawing.
void DrawGameDataRow();

// The "Touch controls: (o) Auto ( ) On ( ) Off" row: in_touchControls, the
// on-screen controls' setting (sys/eacp/Touch.h), also the web page's Touch
// button. On every platform; greyed out with "(none on this platform)" where
// nothing draws on-screen controls (a desktop app), decided at run time.
// Inside an ImGui window, while ImGui is drawing.
void DrawTouchControlsRow();

} // namespace QuickStart

#endif // NEO_FRAMEWORK_QUICKSTART_H_
