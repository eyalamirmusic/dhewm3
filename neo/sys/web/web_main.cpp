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
the engine's own search finds nothing there and falls back to the demo. What
outlives a reload is sys/web/Storage.js's: the save path (config, savegames)
is kept in the browser's IndexedDB, and so is a copy of the demo pk4.

===========================================================================
*/

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <string>

#include <emscripten.h>

#include <eacp/Core/App/Clipboard.h>

#include "sys/eacp/Platform.h"

#include "sys/platform.h"
#include "idlib/Str.h"
#include "framework/Common.h"
#include "framework/CmdSystem.h"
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
can still pick a lower preset in the menu.
================
*/
int Sys_GetSystemRam( void ) {
	// With no config.spec yet the engine picks the preset from this, after the
	// one Sys_ForceLowGraphics asked for, so it has to agree.
	return Sys_ForceLowGraphics() ? 256 : 1024;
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
