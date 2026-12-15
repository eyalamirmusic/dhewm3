/*
===========================================================================

Doom 3 GPL Source Code
Copyright (C) 1999-2011 id Software LLC, a ZeniMax Media company.

This file is part of the Doom 3 GPL Source Code ("Doom 3 Source Code").

Doom 3 Source Code is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Doom 3 Source Code is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Doom 3 Source Code.  If not, see <http://www.gnu.org/licenses/>.

In addition, the Doom 3 Source Code is also subject to certain additional terms. You should have received a copy of these additional terms immediately following the terms and conditions of the GNU General Public License which accompanied the Doom 3 Source Code.  If not, please request a copy in writing from id Software at the address below.

If you have questions concerning this license or the applicable additional terms, you may contact in writing id Software LLC, c/o ZeniMax Media Inc., Suite 120, Rockville, Maryland 20850 USA.

===========================================================================
*/

// The threading half of the platform layer, on eacp's threads. Nothing here
// needs a window system, so every host shares it unchanged.

#include <chrono>
#include <thread>

#include <eacp/Core/Threads/Mutex.h>
#include <eacp/Core/Threads/Thread.h>
#include <eacp/Core/Threads/ThreadUtils.h>

#include "sys/platform.h"
#include "framework/Common.h"

#include "sys/sys_public.h"

// What xthreadInfo::threadHandle points at. Declared but never defined in
// sys_public.h, so this is the only place its shape is known.
struct sysThread_t {
	eacp::Threads::Thread	thread;
};

// Recursive, and it has to be: the engine re-enters a critical section it
// already holds. idSoundWorldLocal::ProcessDemoCommand takes
// CRITICAL_SECTION_ZERO around ReadFromSaveGame, whose first act is
// ClearAllSoundEmitters, which takes it again (snd_world.cpp:340 and :203).
// That was never a bug: both implementations this API has ever had are
// recursive - Win32's CRITICAL_SECTION by definition, and SDL_CreateMutex,
// which documents itself as reentrant.
static eacp::Threads::RecursiveMutex	mutex[MAX_CRITICAL_SECTIONS];

// The trigger events have a lock of their own, a plain one, because a
// condition variable waits on a plain lock. It used to be the recursive
// CRITICAL_SECTION_SYS, which nothing but this file ever took, and only ever
// once at a time (Sys_WaitForEvent and Sys_TriggerEvent each take it
// themselves), so the recursion was never used.
static eacp::Threads::Mutex				eventMutex;
static eacp::Threads::ConditionVariable	cond[MAX_TRIGGER_EVENTS];
static bool						signaled[MAX_TRIGGER_EVENTS] = { };
static bool						waiting[MAX_TRIGGER_EVENTS] = { };

static xthreadInfo	*thread[MAX_THREADS] = { };
static size_t		thread_count = 0;

static bool				mainThreadIDset = false;
static uint64_t			mainThreadID = 0;

/*
==============
Sys_Sleep
==============
*/
void Sys_Sleep(int msec) {
#ifdef __EMSCRIPTEN__
	// The page's thread is the browser's, and Emscripten's sleep is a busy
	// loop that would freeze it. Nothing on the web runs beside the engine for
	// a sleep to wait for: there are no threads (see Sys_CreateThread).
	(void)msec;
#else
	std::this_thread::sleep_for( std::chrono::milliseconds( msec ) );
#endif
}

/*
==================
Sys_InitThreads
==================
*/
void Sys_InitThreads() {
	mainThreadID = eacp::Threads::currentThreadId();
	mainThreadIDset = true;

	// The mutexes and condition variables are objects with lifetimes of their
	// own, so there is nothing to create. What remains is the state the
	// trigger events carry on top of them.
	for (int i = 0; i < MAX_TRIGGER_EVENTS; i++) {
		signaled[i] = false;
		waiting[i] = false;
	}

	for (int i = 0; i < MAX_THREADS; i++)
		thread[i] = NULL;

	thread_count = 0;
}

/*
==================
Sys_ShutdownThreads
==================
*/
void Sys_ShutdownThreads() {
	for (size_t i = 0; i < thread_count; i++) {
		if (!thread[i])
			continue;

		Sys_Printf("WARNING: Thread '%s' still running\n", thread[i]->name);

		// There is no killing a thread, so it is left to run - detached, since
		// destroying a Thread that still runs would join it and hang here.
		sysThread_t *handle = thread[i]->threadHandle;
		if (handle) {
			handle->thread.detach();
			delete handle;
			thread[i]->threadHandle = NULL;
		}

		thread[i] = NULL;
	}

	for (int i = 0; i < MAX_TRIGGER_EVENTS; i++) {
		signaled[i] = false;
		waiting[i] = false;
	}

	thread_count = 0;
}

/*
==================
Sys_EnterCriticalSection
==================
*/
void Sys_EnterCriticalSection(int index) {
	assert(index >= 0 && index < MAX_CRITICAL_SECTIONS);

	mutex[index].lock();
}

/*
==================
Sys_LeaveCriticalSection
==================
*/
void Sys_LeaveCriticalSection(int index) {
	assert(index >= 0 && index < MAX_CRITICAL_SECTIONS);

	mutex[index].unlock();
}

/*
======================================================
wait and trigger events

the semantics match the win32 version. signals raised while no one is waiting
stay raised until a wait happens (which then does a simple pass-through)

NOTE: all the events share one lock. The wait releases it atomically with
starting to wait and takes it back before returning, so the potential for
wasted lock waits is very low.
======================================================
*/

/*
==================
Sys_WaitForEvent
==================
*/
void Sys_WaitForEvent(int index) {
	assert(index >= 0 && index < MAX_TRIGGER_EVENTS);

#ifdef __EMSCRIPTEN__
	// Only the threads Sys_CreateThread does not start on the web wait.
	signaled[index] = false;
	return;
#endif

	eacp::Threads::ScopedLock lock( eventMutex );

	assert(!waiting[index]);	// WaitForEvent from multiple threads? that wouldn't be good
	if (signaled[index]) {
		// emulate windows behaviour: signal has been raised already. clear and keep going
		signaled[index] = false;
	} else {
		waiting[index] = true;
		cond[index].wait( lock );
		waiting[index] = false;
	}
}

/*
==================
Sys_TriggerEvent
==================
*/
void Sys_TriggerEvent(int index) {
	assert(index >= 0 && index < MAX_TRIGGER_EVENTS);

	eacp::Threads::ScopedLock lock( eventMutex );

	if (waiting[index]) {
		cond[index].notifyOne();
	} else {
		// emulate windows behaviour: if no thread is waiting, leave the signal on so next wait keeps going
		signaled[index] = true;
	}
}

/*
==================
Sys_CreateThread
==================
*/
void Sys_CreateThread(xthread_t function, void *parms, xthreadInfo& info, const char *name) {
#ifdef __EMSCRIPTEN__
	// The engine is single-threaded on the web. The executable is -pthread,
	// but only so that MakeASound can play the sound from an AudioWorklet;
	// its few prestarted workers are not for the engine, a browser's main
	// thread cannot start another without yielding, and the engine's code
	// (WebGPU above all) stays on the page's thread. Each thread the engine starts has a main-thread
	// stand-in instead: the async tic is run from idCommonLocal::Frame, and the
	// file system's background reads are done inline. The handle stays NULL,
	// which is what Sys_DestroyThread and the engine's own checks read as
	// "no thread".
	(void)function;
	(void)parms;
	info.name = name;
	info.threadHandle = NULL;
	info.threadId = 0;
	common->DPrintf( "Sys_CreateThread: no threads on the web, '%s' not started\n", name );
	return;
#endif

	Sys_EnterCriticalSection();

	sysThread_t *handle = new sysThread_t;

	// Named, so it shows up as itself in a debugger or a profiler.
	eacp::Threads::ThreadOptions options;
	options.name = name;
	handle->thread.setOptions( options );

	info.name = name;
	info.threadHandle = handle;
	info.threadId = 0;

	// The engine's thread functions return an int that nothing ever reads -
	// it was SDL's signature, not a result. Discarded here rather than plumbed
	// somewhere it would go on being ignored.
	//
	// xthreadInfo::threadId is filled in on the thread itself, the one place
	// its id can be read. Nothing outside this file reads it, but a thread id
	// is the sort of thing a debugger session wants to see. This holds the
	// critical section until the thread is registered, so the thread waits.
	xthreadInfo *infoPtr = &info;
	handle->thread.start( [infoPtr, function, parms]() {
		Sys_EnterCriticalSection();
		infoPtr->threadId = eacp::Threads::currentThreadId();
		Sys_LeaveCriticalSection();

		function( parms );
	} );

	if (thread_count < MAX_THREADS)
		thread[thread_count++] = &info;
	else
		common->DPrintf("WARNING: MAX_THREADS reached\n");

	Sys_LeaveCriticalSection();
}

/*
==================
Sys_DestroyThread
==================
*/
void Sys_DestroyThread(xthreadInfo& info) {
#ifdef __EMSCRIPTEN__
	if (!info.threadHandle) { // never started, see Sys_CreateThread
		info.name = NULL;
		return;
	}
#endif

	assert(info.threadHandle);

	info.threadHandle->thread.join();
	delete info.threadHandle;

	info.name = NULL;
	info.threadHandle = NULL;
	info.threadId = 0;

	Sys_EnterCriticalSection();

	for (size_t i = 0; i < thread_count; i++) {
		if (&info == thread[i]) {
			thread[i] = NULL;

			size_t j;
			for (j = i + 1; j < thread_count; j++)
				thread[j - 1] = thread[j];

			thread[j - 1] = NULL;
			thread_count--;

			break;
		}
	}

	Sys_LeaveCriticalSection( );
}

/*
==================
Sys_GetThreadName
find the name of the calling thread
==================
*/
const char *Sys_GetThreadName(int *index) {
	const char *name;

	Sys_EnterCriticalSection();

	for (size_t i = 0; i < thread_count; i++) {
		if (thread[i] && thread[i]->threadHandle && thread[i]->threadHandle->thread.isCurrentThread()) {
			if (index)
				*index = (int)i;

			name = thread[i]->name;

			Sys_LeaveCriticalSection();

			return name;
		}
	}

	if (index)
		*index = -1;

	Sys_LeaveCriticalSection();

	return "main";
}


/*
==================
Sys_IsMainThread
returns true if the current thread is the main thread
==================
*/
bool Sys_IsMainThread() {
	if ( mainThreadIDset )
		return eacp::Threads::currentThreadId() == mainThreadID;
	// if this is called before mainThreadID is set, we haven't created
	// any threads yet so it should be the main thread
	return true;
}
