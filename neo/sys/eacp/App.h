/*
===========================================================================

dhewm 3 on eacp - the application object Apps::run<T>() owns.

===========================================================================
*/

#pragma once

#include "Input.h"
#include "View.h"

#include "../../framework/Licensee.h"

#ifdef D3_IOS
#include "../ios/IOSHost.h"
#endif

#include <eacp/Graphics/Input/GameInput.h>
#include <eacp/Graphics/Window/Window.h>

namespace dhewm3
{
// r_mode 15, dhewm3's default, and the size R_InitOpenGL will ask for once the
// engine is the one opening the window. A fixed number rather than a share of
// the display, because it is the engine's cvar that owns this and the window
// is about to start being sized from it.
constexpr auto defaultWindowWidth = 1920;
constexpr auto defaultWindowHeight = 1080;

inline Graphics::WindowOptions windowOptions()
{
    auto options = Graphics::WindowOptions {};

    options.width = defaultWindowWidth;
    options.height = defaultWindowHeight;
    options.title = ENGINE_VERSION;

    return options;
}

struct App
{
    App()
    {
        window.setContentView(view);
        view.focus();

        // Key focus, which the input layer needs for two things: the grab is
        // released while another app is in front, and everything held is
        // released with it. macOS delivers key-up to the key window alone, so a
        // Cmd-Tab with W down would otherwise leave the player walking into a
        // wall until that key is pressed and released again.
        //
        // On the window rather than on the view because that is where the
        // platform reports it: a view has focus within a window, and this is
        // the window having it within the session.
        window.events.onActivationChanged = [](bool isKey)
        { Input::setFocus(isKey); };

        Input::setGameInput(&gameInput);

#ifdef D3_IOS
        // The touch controls over the view, and the app's lifecycle
        // (sys/ios/IOSHost.h).
        IOS::attach(view);
#endif
    }

    ~App() { Input::setGameInput(nullptr); }

    Graphics::Window window {windowOptions()};

    // The game's keyboard and mouse (Input.h). Between the window, which it
    // listens to and must outlive it, and the view, whose destructor is where
    // the engine shuts down - so nothing the engine does on its way out finds
    // it gone.
    Graphics::GameInput gameInput {window};

    View view;
};
} // namespace dhewm3
