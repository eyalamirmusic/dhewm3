/*
===========================================================================

dhewm 3 on eacp - what the shared Sys_ layer (sys/eacp/Sys.cpp) and the
per-platform files beside it (sys/posix/, sys/win32/, sys/web/,
sys/eacp/Platform-Apple.mm) say to each other and to Main.cpp.

===========================================================================
*/

#pragma once

#include <string>

#include <eacp/Core/Utils/FilePath.h>

// Resolves PATH_EXE / PATH_BASE / PATH_SAVE / PATH_CONFIG (sys/eacp/Sys.cpp),
// and on macOS and iOS makes PATH_BASE the working directory. Called first
// thing in main(), before anything reads a path: the log is opened in
// PATH_SAVE, and the file system is built on PATH_BASE.
void Sys_InitPaths( void );

// PATH_SAVE as Sys_InitPaths resolved it, for the log, which is opened before
// idlib is up and so before an idStr can be used.
const char *Sys_SavePath( void );

// A fatal error's message, in the platform's alert (eacp's showAlert), and
// back once it has been dismissed - or at once where nothing can be shown.
// Sys_Error calls it on every host before the process goes.
void Sys_ShowFatalError( const char *text );

// True while Sys_ShowFatalError waits for its alert to be dismissed. The view
// draws no frames meanwhile: the alert's turn of the event loop would
// otherwise run the engine's frame inside the error it is reporting.
bool Sys_IsShowingFatalError( void );

// Starts the process idSysLocal::StartProcess was asked to start once the
// game has shut down, if any. Called by Sys_Quit on the way out.
void Sys_StartExitProcess( void );

// The engine's paths are narrow strings handed to fopen, which on Windows
// means the ANSI code page rather than UTF-8; eacp's are UTF-8 everywhere.
// These two convert at the boundary: the identity off Windows, and on Windows
// (sys/win32/win_main.cpp) through UTF-16, falling back to the 8.3 short name
// for a path the code page cannot spell, as the engine always has.
eacp::FilePath	Sys_FilePath( const char *enginePath );
std::string		Sys_EnginePath( const eacp::FilePath &path );

#ifdef _WIN32

// Opens Documents/My Games/dhewm3/dhewm3log.txt and points stdout at it,
// starts the clock Sys_MillisecondsPrecise reads and installs the crash
// handlers. Defined in sys/win32/win_main.cpp, called after Sys_InitPaths.
void Win_EarlyInit( void );

// Where a Doom 3 installed from the CD or through Steam is, from the
// registry: PATH_BASE's fallback when there is no game data beside the
// executable. Defined in sys/win32/win_main.cpp.
bool Win_FindInstalledDoom3( std::string &path );

#endif
