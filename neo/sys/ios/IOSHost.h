/*
===========================================================================

dhewm 3 on eacp - what the iOS host adds to the shared one in sys/eacp/.

Three things a phone needs and a desktop window does not:

  - the on-screen touch controls (TouchOverlay.mm): a native view over the
    game's with a move stick, a look area and buttons, laid out like the web
    build's sys/web/touch.js and feeding the engine through the same
    functions (sys/eacp/Touch.h);
  - the app's lifecycle (Lifecycle.mm): pausing the game, the sound and the
    rendering when the app stops being active, resuming when it comes back,
    and answering memory warnings;
  - the screen fit lives in sys/eacp/GLimp.cpp, where the other hosts' is.

Everything here runs on the main thread, as the engine does.

===========================================================================
*/

#pragma once

namespace eacp::GPU
{
class GPUView;
}

namespace dhewm3::IOS
{
// Puts the touch controls over the view and starts listening to the app's
// lifecycle. Once, from App's constructor, after the view is in the window.
void attach(eacp::GPU::GPUView& view);

// Once a refresh, from View::update: shows the controls that belong to what
// the engine is showing.
void frame();

// Whether the app is not active - in the background, or behind the app
// switcher, a call or Control Centre. Nothing is rendered while it is.
bool suspended();

// Lets go of everything the touch controls hold (TouchOverlay.mm).
void releaseTouchControls();
} // namespace dhewm3::IOS
