/*
===========================================================================

dhewm 3 on eacp - the browser's half of what sys/linux/linux_main.cpp is on
Linux: where the game's files live, how much memory there is, the clipboard,
and opening a URL.

Everything else on the Sys_ side is sys/posix/ (with its __EMSCRIPTEN__
branches: no terminal, no signals, no sleeping, an exit that ends the
runtime), and the window, the input, the GPU and the main loop are eacp's
(sys/eacp/Main.cpp), as on the other hosts.

A page's file system is Emscripten's in-memory one: empty at the start, and
gone on a reload. The game data is the demo sys/eacp/DemoData.cpp streams into
it, handed to the engine as fs_cdpath; the base path is an empty directory, so
the engine's own search finds nothing there and falls back to the demo - unless
the player chose their own Doom 3 on the page (sys/web/GameData.js), whose paks
sys/web/Storage.js writes to the base path's base/ before main(). What
outlives a reload is sys/web/Storage.js's: the save path (config, savegames)
is kept in the browser's IndexedDB, and so is a copy of the demo pk4; the
player's own Doom 3 is kept in the Origin Private File System.

===========================================================================
*/

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <string>

#include <emscripten.h>
#include <emscripten/heap.h>

#include <eacp/Core/App/Clipboard.h>

#include "sys/eacp/Platform.h"

#include "sys/platform.h"
#include "idlib/Str.h"
#include "framework/Common.h"
#include "framework/CmdSystem.h"
#include "framework/CVarSystem.h"
#include "sys/sys_local.h"
#include "sys/posix/posix_public.h"

static const char base_path[] = "/dhewm3";
static const char exe_path[] = "/dhewm3/dhewm3";
static const char save_path[] = "/home/web_user/dhewm3";

const char* Posix_GetExePath() {
	return exe_path;
}

const char* Posix_GetSavePath() {
	return save_path;
}

bool Sys_GetPath(sysPath_t type, idStr &path) {
	switch(type) {
	case PATH_BASE:
		path = base_path;
		return true;

	case PATH_CONFIG:
	case PATH_SAVE:
		path = save_path;
		return true;

	case PATH_EXE:
		path = exe_path;
		return true;
	}

	return false;
}

void Sys_InitPaths( void ) {
	mkdir( base_path, 0777 );
	mkdir( "/home/web_user", 0777 );
	mkdir( save_path, 0777 );
}

// sys/web/Storage.js, which mounts save_path from the browser's storage
// before main() and saves it back when this asks.
extern "C" void dhewm3_storage_save_soon( void );

void Sys_SaveFilesSoon( void ) {
	dhewm3_storage_save_soon();
}

/*
==================
Sys_FadeOutSoundWhileBlocked

The sound reaches the page through miniaudio's ScriptProcessorNode, whose
callback runs on the page's own thread. While a level loads that thread is
busy, the callback cannot run, and the browser keeps playing the node's last
block over and over - a buzz for as long as the load takes.

This puts a GainNode between the node and the speakers (once per device) and
ramps it down. An AudioParam ramp is carried out by the browser's audio thread,
so it runs while the page's thread is blocked. The fade back in is armed with
a timeout, which can only fire once the page's thread is free again - after
the load, however it ended (an error included) - and waits a little first, so
the audio that was queued before the load and the node's stale blocks are
played silent, not heard.
==================
*/
EM_JS( void, dhewm3_fade_out_sound_while_blocked, ( int fadeOutMs, int holdMs, int fadeInMs ), {
	const miniaudio = globalThis.miniaudio;

	if ( !miniaudio || !miniaudio.devices )
		return;

	const outputs = [];

	for ( const device of miniaudio.devices ) {
		if ( !device || !device.webaudio || !device.scriptNode )
			continue;

		const context = device.webaudio;

		if ( !device.dhewm3Gain ) {
			const gain = context.createGain();
			gain.connect( context.destination );
			device.scriptNode.disconnect();
			device.scriptNode.connect( gain );
			device.dhewm3Gain = gain;
		}

		const param = device.dhewm3Gain.gain;
		const now = context.currentTime;

		if ( param.cancelAndHoldAtTime ) {
			param.cancelAndHoldAtTime( now );
		} else {
			param.cancelScheduledValues( now );
			param.setValueAtTime( param.value, now );
		}
		param.linearRampToValueAtTime( 0, now + fadeOutMs / 1000 );
		outputs.push( device );
	}

	clearTimeout( globalThis.dhewm3SoundFadeIn );
	globalThis.dhewm3SoundFadeIn = setTimeout( () => {
		for ( const device of outputs ) {
			const param = device.dhewm3Gain.gain;
			const now = device.webaudio.currentTime;
			const start = now + holdMs / 1000;

			param.cancelScheduledValues( 0 );
			param.setValueAtTime( 0, now );
			param.setValueAtTime( 0, start );
			param.linearRampToValueAtTime( 1, start + fadeInMs / 1000 );
		}
	}, 0 );
} );

void Sys_FadeOutSoundWhileBlocked( void ) {
	// fade out, then once unblocked: silent for long enough to drain what
	// was queued before (s_mixAhead, 120 ms on the web), then fade in
	dhewm3_fade_out_sound_while_blocked( 100, 200, 300 );
}

/*
===============
Sys_Shutdown
===============
*/
void Sys_Shutdown( void ) {
	Posix_Shutdown();
}

/*
================
Sys_GetSystemRam

In megabytes. A page cannot ask, and what the engine does with the answer is
pick com_machineSpec - so this is chosen to land on "Ultra", the default the
desktop builds get too. Its uncompressed textures share the 4 GB wasm32 can
address with the demo pk4 in the in-memory file system; anyone short of memory
can still pick a lower preset in the menu. A phone or tablet gets "Low"
(Sys_IsMemoryConstrainedDevice).
================
*/
int Sys_GetSystemRam( void ) {
	// With no config.spec yet the engine picks the preset from this, after the
	// one Sys_ForceLowGraphics or Sys_IsMemoryConstrainedDevice asked for, so
	// it has to agree.
	return ( Sys_ForceLowGraphics() || Sys_IsMemoryConstrainedDevice() ) ? 256 : 1024;
}

/*
================
Sys_IsMemoryConstrainedDevice

Module.dhewm3MemoryConstrained, which sys/web/index.html sets on iOS/iPadOS
and on other touch-first devices (phones, tablets). iOS kills a Safari tab's
whole web process once it passes a memory limit far below what a desktop
browser allows - no WebGPU "device lost", no wasm out-of-memory error, the
page just dies and reloads. Ultra's uncompressed textures plus the heap and
the demo pk4 in the in-memory file system get close to that limit on the
demo's first map and over it on game/demo_mars_city2, the Quick Start map
(58 monsters, every weapon), so such a device starts on the Low preset
(Common.cpp, InitGame).
================
*/
EM_JS( int, dhewm3_memory_constrained, ( void ), {
	return Module['dhewm3MemoryConstrained'] ? 1 : 0;
} );

bool Sys_IsMemoryConstrainedDevice( void ) {
	return dhewm3_memory_constrained() != 0;
}

/*
================
Sys_NoteMapLoad

Diagnostics for a page that dies while loading a level (on iOS, most likely
the tab's process killed for memory, which leaves no error behind): before the
load a note with the map and the size of the wasm heap goes to localStorage,
and once the level is in, the note is removed. sys/web/index.html reports a
note left over from the last visit. Both ends are logged to the console too.
================
*/
EM_JS( void, dhewm3_note_map_load, ( const char *map, int done, double heapBytes ), {
	const name = UTF8ToString( map );
	const heapMB = Math.round( heapBytes / ( 1024 * 1024 ) );
	const key = 'dhewm3.mapLoadInProgress';
	try {
		if ( done ) {
			localStorage.removeItem( key );
		} else {
			localStorage.setItem( key, JSON.stringify( { map: name, heapMB: heapMB, time: Date.now() } ) );
		}
	} catch ( e ) {
	}
	console.log( 'dhewm3: ' + ( done ? 'loaded ' : 'loading ' ) + name + ', wasm heap ' + heapMB + ' MB' );
} );

void Sys_NoteMapLoad( const char *mapName, bool done ) {
	dhewm3_note_map_load( mapName, done ? 1 : 0, (double)emscripten_get_heap_size() );
}

/*
================
Sys_ForceLowGraphics

Module.dhewm3LowGraphics, which sys/web/index.html sets when it reloaded the
page because the browser lost the WebGPU device (most often for want of
memory, which Ultra's uncompressed textures at 1920x1080 ask a lot of). Set for
that one start only: what it does is written to the config, which the player
can change in the menu as usual.
================
*/
EM_JS( int, dhewm3_force_low_graphics, ( void ), {
	return Module['dhewm3LowGraphics'] ? 1 : 0;
} );

bool Sys_ForceLowGraphics( void ) {
	return dhewm3_force_low_graphics() != 0;
}

/*
================
Sys_CanChooseGameData
Sys_ChooseGameData
Sys_CanSwitchGameData
Sys_SwitchGameData

The page chooses the game data before the engine is loaded
(sys/web/GameData.js), so a choice made in the menus reloads it into that:
?gameData=choose shows its chooser, ?gameData=demo goes back to the demo.
Sys_GameDataDescription is the desktop's (sys/eacp/GameData.cpp): it goes by
fs_game, which is the same question here.

A phone or tablet is not offered the full game: its 1.5 GB of paks would sit
in the in-memory file system, which is far more than such a browser lets a
page have (the page blocks it too).
================
*/
EM_JS( void, dhewm3_reload_with_game_data, ( const char *what ), {
	const url = new URL( location.href );
	url.searchParams.set( 'gameData', UTF8ToString( what ) );
	location.href = url.href;
} );

bool Sys_CanChooseGameData( idStr &whyNot ) {
	if ( Sys_IsMemoryConstrainedDevice() ) {
		whyNot = "The full game needs about 1.5 GB: more than a phone or tablet browser allows.";
		return false;
	}
	whyNot.Clear();
	return true;
}

void Sys_ChooseGameData( void ) {
	idStr whyNot;
	if ( !Sys_CanChooseGameData( whyNot ) ) {
		return;
	}
	Sys_SaveFilesSoon();
	dhewm3_reload_with_game_data( "choose" );
}

bool Sys_CanSwitchGameData( const char *to ) {
	return idStr::Icmp( to, "demo" ) == 0
		&& idStr::Icmp( cvarSystem->GetCVarString( "fs_game" ), "demo" ) != 0;
}

void Sys_SwitchGameData( const char *to ) {
	if ( Sys_CanSwitchGameData( to ) ) {
		dhewm3_reload_with_game_data( "demo" );
	}
}

/*
==================
Sys_DoStartProcess

There are no processes to start in a page.
==================
*/
void Sys_DoStartProcess( const char *exeName, bool dofork ) {
	(void)dofork;
	common->Printf( "Sys_DoStartProcess: cannot start '%s' in the browser\n", exeName );
}

/*
==================
idSysLocal::OpenURL

A new tab. The engine's own "quit after opening it" is not honoured: in a page
that would only end the game behind the tab it just opened.
==================
*/
void idSysLocal::OpenURL( const char *url, bool doexit ) {
	(void)doexit;
	common->Printf( "Open URL: %s\n", url );
	EM_ASM( { window.open( UTF8ToString( $0 ), '_blank', 'noopener' ); }, url );
}

/*
==================
Sys_GetClipboardData
Sys_FreeClipboardData
Sys_SetClipboardData

eacp's clipboard, which on the web has no backend yet: it reads empty and
copies nothing, and every caller copes with that.
==================
*/
char *Sys_GetClipboardData( void ) {
	std::string text = eacp::Clipboard::getText();

	if ( text.empty() ) {
		return NULL;
	}

	char *data = (char *)Mem_Alloc( text.size() + 1 );
	memcpy( data, text.c_str(), text.size() + 1 );

	return data;
}

void Sys_FreeClipboardData( char *data ) {
	Mem_Free( data );
}

void Sys_SetClipboardData( const char *string ) {
	eacp::Clipboard::copyText( string );
}
