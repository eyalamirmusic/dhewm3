/*
===========================================================================

dhewm 3 on eacp - what the window hands the event queue.

The queue and every Sys_* entry point live in Input.cpp; this is the half the
view calls. It is its own header rather than more methods on View because the
two are different jobs: View is the engine's host - it starts it, steps it and
will draw it - and this is the platform's input, which happens to arrive as
callbacks on a view.

There are two feeds, and they split the work by what each is good at.

  - eacp's GameInput (plan.md §6, step 13) is the game's: key presses and
    releases, the mouse buttons and the relative mouse, while the player is in
    game - nothing on screen but the world. On macOS it reads GCKeyboard and
    GCMouse on a high-priority queue of their own, so Shift, Ctrl, Alt and
    Command arrive as keys with a side (gap 9 does not apply), and a fourth
    mouse button has a name. It is drained once a frame, in Sys_GenerateEvents.
  - The view's callbacks are everything else: text (SE_CHAR), key auto-repeat,
    the absolute pointer a menu needs, the wheel GameInput does not report, the
    settings menu's first refusal, and every key and button while a menu, the
    console or an ImGui window is up - because a typed character and the Enter
    after it have to reach the console in the order they were typed, and only
    one feed carries both.

A press is taken only from the feed the current mode belongs to; a release is
taken only from the feed that delivered its press. That is the whole rule
against double delivery, and it is also what lets a key held across a mode
change - W held while Esc opens the menu - be released exactly once.

GameInput's gamepads are a third feed, in every mode: nothing else reports a
pad, so there is nothing to deliver it twice. They are drained with the rest of
GameInput's frame, and Input.cpp's "gamepads" section says what becomes of them.

Everything here runs on the main thread. eacp delivers the view's input from the
run loop and GPUView::update drives common->Frame() off the display link, both on
that thread, so the queue behind this needs no lock: it is filled between frames
and drained inside one. GameInput's own queue is filled from GameController's
thread and is lock-free; it is read here, on the main thread, by snapshot().

===========================================================================
*/

#pragma once

#include <eacp/Graphics/Graphics/Keyboard.h>
#include <eacp/Graphics/View/View.h>

namespace eacp::Graphics
{
class GameInput;
}

namespace dhewm3
{
using namespace eacp;

struct View;

namespace Input
{
// The view whose window owns the pointer. The grab - GLimp_GrabInput, called
// once a frame out of Sys_GenerateEvents - has to reach a Window to lock the
// mouse, and the view is what has one.
//
// Set by View's constructor and cleared by its destructor rather than handed
// over at startup, because the engine's shutdown runs *through* that
// destructor: the grab has to stop finding a window at the moment the view
// stops being one, not at the moment the process exits.
void setView(View* view);
View* getView();

// The game's feed. Owned by App beside the window it reads, and handed over
// here for Sys_GenerateEvents to drain; cleared before it is destroyed.
void setGameInput(Graphics::GameInput* input);
Graphics::GameInput* getGameInput();

// The producers. Each is a no-op until common->Init has run: the window exists
// from before Apps::run's loop starts and the engine is not started until the
// first refresh, so a key pressed in that gap would be resolved against cvars
// that are not registered yet, for an engine that could not receive it.
void keyEvent(const Graphics::KeyEvent& event, bool down);
void mouseButton(const Graphics::MouseEvent& event, bool down);
void mouseMotion(const Graphics::MouseEvent& event);
void mouseWheel(const Graphics::MouseEvent& event);

// The pointer left the window, which is the settings menu's business and not
// the engine's - Doom 3 has no notion of a cursor that is nowhere.
void mouseExited();

// The view's callbacks report Shift, Ctrl, Alt and Command as modifier *state*
// and never as key events on macOS (plan.md §5, gap 9), and Doom 3 binds all but
// Command as ordinary keys - _attack, _strafe and _speed in the stock config. So
// they are polled once a frame and the difference is turned into the down/up
// pair the engine would otherwise never see. In game, while GameInput is
// reading GCKeyboard, it delivers them as keys instead and this presses nothing.
void syncModifiers(const Graphics::ModifierKeys& current);

// Key focus. Losing it releases everything held: macOS delivers key-up to the
// key window alone, so a Cmd-Tab with W down would otherwise leave the player
// walking into a wall until the key is pressed and released again.
void setFocus(bool hasFocus);
} // namespace Input
} // namespace dhewm3
