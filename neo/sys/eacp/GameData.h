/*
===========================================================================

dhewm 3 on eacp - which game data the engine starts on: the free demo
(DemoData.h) or a Doom 3 the player owns.

The choice is made before the engine starts, never inside a running one. On
the desktop it is a folder: picked with the OS's folder chooser on the startup
screen or from the game's own menus (Quick Start, Settings > Game Options),
checked to really be Doom 3, and kept in <PATH_CONFIG>/gamedata.txt. The next
start hands it to the engine as `+set fs_basepath`, in front of the user's own
arguments, so a +set typed on the command line still wins. A choice made from
inside the game restarts the app to take effect.

Without a saved choice, the usual installs (Steam, the Mac retail app, the
Linux packages) are looked for before the demo is downloaded.

The browser does its choosing on the page, before the engine is loaded at all
(sys/web/GameData.js); what this file contributes there is only the
description the menus show.

===========================================================================
*/

#pragma once

#include <functional>
#include <string>
#include <vector>

namespace dhewm3::GameData
{
// What a folder the player pointed at turned out to be.
struct Check
{
    bool ok = false;

    // The Doom 3 root - the directory that has base/ in it - when ok. The
    // chosen folder itself, its parent when base/ was chosen, or a Doom 3.app's
    // Contents/Resources.
    std::string root;

    // Resurrection of Evil (d3xp/pak000.pk4 and pak001.pk4) is there too.
    bool hasD3xp = false;

    // Why it is not Doom 3, when it is not: a sentence for the player.
    std::string problem;
};

Check checkFolder(const std::string& chosen);

// What gamedata.txt says.
struct Choice
{
    enum class Kind
    {
        none, // never chosen: look for an install, else the demo
        demo, // the player chose the demo: no looking
        folder
    };

    Kind kind = Kind::none;
    std::string basepath;

    // fs_game: empty for Doom 3, "d3xp" for Resurrection of Evil.
    std::string game;
};

Choice load();
bool save(const Choice& choice);

// Whether this build can run Resurrection of Evil (the d3xp game library).
bool buildHasD3xp();

// What goes in front of the engine's command line for the saved choice:
// fs_basepath (and fs_game) when a folder is saved and still holds Doom 3,
// nothing otherwise. Looks for a usual install first when nothing was ever
// chosen, and saves the one it finds. Called once, before the engine starts.
std::vector<std::string> startupArguments();

// Shows the OS's folder chooser and checks what was picked. `done` is called
// on the UI thread, once: with the check, or with nullopt-like `cancelled`
// set when nothing was picked (a cancel - or, on Linux for now, no chooser).
struct Picked
{
    bool cancelled = false;
    Check check;
};

void pick(std::function<void(const Picked&)> done);

// Saves `check`'s folder as the choice (with fs_game d3xp if `useD3xp`).
bool saveFolder(const Check& check, bool useD3xp = false);

// Quits the engine and starts the app again, with the arguments it was
// started with. The relaunch happens on the way out, after the engine has
// shut down and written its config.
void restart();

// First thing in main(): in a copy restart() started, waits (a few seconds at
// most) for the copy that started it to be gone. On Windows the new copy is the
// old one's child, and eacp quits an app whose parent exits (in builds that are
// not Authenticode-signed: its parent-death watchdog, for IDEs), unless the
// parent was already gone when its loop started. Does nothing otherwise.
void waitForRestartingCopy();

// Where the running engine's data came from, for the menus (set once at
// startup by View::startEngine).
enum class Source
{
    found,  // the engine found it itself (beside the app, or a +set fs_basepath)
    saved,  // the folder in gamedata.txt
    demo    // the downloaded demo
};

void setSource(Source source);
Source source();
} // namespace dhewm3::GameData
