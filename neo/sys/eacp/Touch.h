/*
===========================================================================

dhewm 3 on eacp - the on-screen touch controls' way into the engine.

Two hosts draw touch controls over the game: the web build's page
(sys/web/touch.js, which calls these through the wasm exports) and iOS
(sys/ios/TouchOverlay.mm, a native view that calls them directly). Both are
the same controls with the same layout, and both feed the engine through
these functions, which sys/eacp/Input.cpp defines as a third input feed - the
comment there says how it shares the keys with the other two.

===========================================================================
*/

#pragma once

#if defined(__EMSCRIPTEN__) || defined(D3_IOS)
#define DHEWM3_TOUCH_CONTROLS 1
#else
#define DHEWM3_TOUCH_CONTROLS 0
#endif

#if DHEWM3_TOUCH_CONTROLS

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
};

extern "C" {
int dhewm3_touch_state();
void dhewm3_touch_action(int index, int down);
void dhewm3_touch_look(float dx, float dy);
void dhewm3_touch_stick(float x, float y);
void dhewm3_touch_pointer(float x, float y, int phase);
}

#endif
