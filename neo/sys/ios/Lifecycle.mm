/*
===========================================================================

dhewm 3 on eacp - the iOS app's lifecycle.

A desktop window that loses focus keeps running; an iOS app that stops being
active is expected to stop: the app switcher, a call, Control Centre or a
notification pulled down take it out of the active state, and going to the
background follows. In the background it may not use the GPU at all - a Metal
command buffer submitted there is an error - and it is suspended a few seconds
later, and may be killed without another word.

So, on leaving the active state:

  - the touch controls and every key let go (a finger lifted while the app
    was not active never sends its touchesEnded),
  - a single-player game in progress is paused the way the player would pause
    it, by opening the main menu over it - which is what stops the game's clock
    and its sounds, and leaves the player where they would expect to be on
    coming back,
  - the sound is muted, and
  - the view stops rendering: continuous mode off, so the display link stops
    asking for frames, and View::render refuses any frame asked for anyway.

And on becoming active again all of that is undone but the menu, which the
player closes when they are ready. eacp's own iOS window does not report
activation (Window::Events::onActivationChanged is a desktop event), so this
listens to UIKit's application notifications directly; they are posted for a
scene-based app too.

A memory warning is logged, and the one thing that is cheap to give back and
costs nothing to rebuild is given back: the file system's directory cache.
The images, models and sounds a level holds are all in use while it is, and
purging them would only have them reloaded on the next frame.

===========================================================================
*/

#include "IOSHost.h"

#include <eacp/GPU/GPU.h>

#import <UIKit/UIKit.h>

#include "sys/eacp/Input.h"

#include "sys/platform.h"
#include "framework/Common.h"
#include "framework/FileSystem.h"
#include "framework/Session_local.h"
#include "sound/sound.h"

namespace dhewm3::IOS
{
void attachTouchOverlay(eacp::GPU::GPUView& view); // TouchOverlay.mm

namespace
{
eacp::GPU::GPUView* hostView = nullptr;
bool notActive = false;
bool pausedGame = false;

void log(const char* message)
{
    // Before common->Init the engine's console drops what it is given, and
    // the lifecycle starts before the engine does.
    if (common != nullptr && common->IsInitialized())
        common->Printf("iOS: %s\n", message);
    else
        NSLog(@"dhewm3 iOS: %s", message);
}

void pause(const char* why)
{
    if (notActive)
        return;

    notActive = true;

    if (common->IsInitialized())
        common->Printf("iOS: %s - pausing\n", why);
    else
        NSLog(@"dhewm3 iOS: %s - pausing", why);

    // The touch controls first: what they hold they let go of through their
    // own feed, which is also what clears their record of it. Then the rest.
    releaseTouchControls();
    Input::setFocus(false);

    if (common->IsInitialized())
    {
        pausedGame = false;

        if (sessLocal.mapSpawned && !sessLocal.IsMultiplayer() && sessLocal.GetActiveMenu() == nullptr)
        {
            sessLocal.StartMenu();
            pausedGame = true;
            common->Printf("iOS: opened the main menu over the game\n");
        }

        soundSystem->SetMute(true);
    }

    if (hostView != nullptr)
        hostView->setContinuous(false);
}

void resume(const char* why)
{
    if (!notActive)
        return;

    notActive = false;

    if (common->IsInitialized())
        common->Printf("iOS: %s - resuming%s\n", why,
                       pausedGame ? " (the game stays paused in the menu)" : "");
    else
        NSLog(@"dhewm3 iOS: %s - resuming", why);

    Input::setFocus(true);

    if (common->IsInitialized())
        soundSystem->SetMute(false);

    if (hostView != nullptr)
        hostView->setContinuous(true);
}

void memoryWarning()
{
    if (!common->IsInitialized())
    {
        log("memory warning before the engine started");
        return;
    }

    common->Printf("iOS: memory warning (map loaded: %s) - clearing the file "
                   "system's directory cache\n",
                   sessLocal.mapSpawned ? "yes" : "no");

    fileSystem->ClearDirCache();
}

void observe(NSString* name, void (^block)(void))
{
    [[NSNotificationCenter defaultCenter] addObserverForName:name
                                                      object:nil
                                                       queue:[NSOperationQueue mainQueue]
                                                  usingBlock:^(NSNotification*) { block(); }];
}
} // namespace

void attach(eacp::GPU::GPUView& view)
{
    hostView = &view;

    attachTouchOverlay(view);

    observe(UIApplicationWillResignActiveNotification, ^{ pause("no longer active"); });
    observe(UIApplicationDidEnterBackgroundNotification, ^{
        log("entered the background");
        pause("in the background");
    });
    observe(UIApplicationWillEnterForegroundNotification, ^{ log("coming back to the foreground"); });
    observe(UIApplicationDidBecomeActiveNotification, ^{ resume("active again"); });
    observe(UIApplicationDidReceiveMemoryWarningNotification, ^{ memoryWarning(); });
}

bool suspended()
{
    return notActive;
}
} // namespace dhewm3::IOS
