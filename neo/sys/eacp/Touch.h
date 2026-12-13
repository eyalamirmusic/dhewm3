/*
===========================================================================

dhewm 3 on eacp - the on-screen touch controls' way into the engine.

Two hosts draw touch controls over the game: the web build's page
(sys/web/touch.js, which calls these through the wasm exports) and iOS
(sys/ios/TouchOverlay.mm, a native view that calls them directly). Both are
the same controls with the same layout, and both feed the engine through
these functions, which sys/eacp/Input.cpp defines as a third input feed - the
comment there says how it shares the keys with the other two.

All of it is compiled on every platform; nothing here is decided at compile
time. A host says it is there (dhewm3_touch_host_attached), and whether its
controls are on screen is the engine's to say: the in_touchControls cvar (-1
auto, 0 off, 1 on, archived to dhewm.cfg), where auto is eacp's
Graphics::primaryPointerIsTouch(). Hosts read it as DHEWM3_TOUCH_STATE_WANTED;
the web page's Touch button and the Quick Start panel (framework/QuickStart.cpp)
set it. A desktop app has no host - no on-screen controls are drawn there - so
the setting is kept but has nothing to show, and the Quick Start panel says so.

===========================================================================
*/

#pragma once

// The actions, by index: what the controls' buttons stand for.
enum dhewm3TouchAction
{
    DHEWM3_TOUCH_MENU = 0, // Escape
    DHEWM3_TOUCH_FIRE = 1,
    DHEWM3_TOUCH_JUMP = 2,
    DHEWM3_TOUCH_CROUCH = 3,
    DHEWM3_TOUCH_RELOAD = 4,
    DHEWM3_TOUCH_NEXT_WEAPON = 5,
    DHEWM3_TOUCH_PREV_WEAPON = 6,
    DHEWM3_TOUCH_FLASHLIGHT = 7,
    DHEWM3_TOUCH_PDA = 8,
    DHEWM3_TOUCH_RUN = 9
};

// dhewm3_touch_state's bits.
enum
{
    DHEWM3_TOUCH_STATE_INPUT = 1,   // the engine takes input
    DHEWM3_TOUCH_STATE_GAME = 2,    // in game (relative mouse)
    DHEWM3_TOUCH_STATE_MENU = 4,    // a menu is open
    DHEWM3_TOUCH_STATE_CONSOLE = 8, // the console is down
    DHEWM3_TOUCH_STATE_WANTED = 16, // the controls are to be shown (in_touchControls)
};

// in_touchControls' values.
enum
{
    DHEWM3_TOUCH_CONTROLS_AUTO = -1, // where the primary pointer is a finger
    DHEWM3_TOUCH_CONTROLS_OFF = 0,
    DHEWM3_TOUCH_CONTROLS_ON = 1,
};

extern "C" {
// From a host that draws the controls, once, before it first asks for the state.
void dhewm3_touch_host_attached();
// Whether one has: whether this platform has on-screen controls at all.
int dhewm3_touch_host_present();

int dhewm3_touch_state();
int dhewm3_touch_controls_mode();
void dhewm3_touch_set_controls_mode(int mode);
void dhewm3_touch_action(int index, int down);
void dhewm3_touch_look(float dx, float dy);
void dhewm3_touch_stick(float x, float y);
void dhewm3_touch_pointer(float x, float y, int phase);
}
