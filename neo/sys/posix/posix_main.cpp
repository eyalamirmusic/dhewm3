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

/*
The POSIX hosts' half of the Sys_ layer (macOS, iOS, Linux and the web) - what
eacp has no word for: the precise clock, the crash signals and their
backtrace, the terminal the game was started from, and the log beside it.
Everything the hosts share beyond that is in sys/eacp/Sys.cpp.
*/

#include <eacp/Core/Utils/Files.h>

#include <sys/types.h>
#include <sys/stat.h>
#include <errno.h>
#include <limits.h>
#include <unistd.h>
#include <sys/time.h>
#include <termios.h>
#include <signal.h>
#include <fcntl.h>

#include "sys/platform.h"
#include "idlib/containers/StrList.h"
#include "framework/FileSystem.h"
#include "framework/KeyInput.h"
#include "framework/EditField.h"
#include "framework/Licensee.h"
#include "sys/sys_local.h"

#include "sys/eacp/Platform.h"
#include "sys/posix/posix_public.h"


#ifdef __APPLE__ // for clock_get_time() in Sys_MillisecondsPrecise()
#include <mach/clock.h>
#include <mach/mach.h>
#endif

#ifdef __EMSCRIPTEN__ // the browser: no terminal, no signals, and an exit that has to end the runtime
#include <emscripten.h>
#endif

#define					COMMAND_HISTORY 64

static int				input_hide = 0;

idEditField				input_field;
static char				input_ret[256];

static idStr			history[ COMMAND_HISTORY ];	// cycle buffer
static int				history_count = 0;			// buffer fill up
static int				history_start = 0;			// current history start
static int				history_current = 0;			// goes back in history
idEditField				history_backup;				// the base edit line

// terminal support
idCVar in_tty( "in_tty", "1", CVAR_BOOL | CVAR_INIT | CVAR_SYSTEM, "terminal tab-completion and history" );

static bool				tty_enabled = false;
static struct termios	tty_tc;

// pid - useful when you attach to gdb..
idCVar com_pid( "com_pid", "0", CVAR_INTEGER | CVAR_INIT | CVAR_SYSTEM, "process id" );

// exit - quit - error --------------------------------------------------------

static int set_exit = 0;

static FILE* consoleLog = NULL;
void Sys_VPrintf(const char *msg, va_list arg);

#ifdef snprintf
  // I actually wanna use real snprintf here, not idStr:snPrintf(),
  // so get rid of the use_idStr_snPrintf #define
  #undef snprintf
#endif

/*
================
Posix_Exit
================
*/
void Posix_Exit(int ret) {
	if ( tty_enabled ) {
		Sys_Printf( "shutdown terminal support\n" );
		if ( tcsetattr( 0, TCSADRAIN, &tty_tc ) == -1 ) {
			Sys_Printf( "tcsetattr failed: %s\n", strerror( errno ) );
		}
	}

	// process spawning. it's best when it happens after everything has shut down
	Sys_StartExitProcess();

	if(consoleLog != NULL) {
		fclose(consoleLog);
		consoleLog = NULL;
	}

#ifdef __EMSCRIPTEN__
	// In a page this is reached from inside an animation frame, with eacp
	// holding the runtime alive. A plain exit() would only stop this frame and
	// leave the next one calling into an engine that has shut down; this one
	// ends the runtime for good (eacp cancels its frames and timers on the way
	// out) and never returns, which is what every caller of Sys_Quit assumes.
	emscripten_force_exit( set_exit ? set_exit : ret );
#endif

	// in case of signal, handler tries a common->Quit
	// we use set_exit to maintain a correct exit code
	if ( set_exit ) {
		exit( set_exit );
	}
	exit( ret );
}

/*
================
Posix_SetExit
================
*/
void Posix_SetExit(int ret) {
	set_exit = 0;
}

/*
================
Sys_Quit
================
*/
void Sys_Quit(void) {
	Posix_Exit( EXIT_SUCCESS );
}

/*
=================
Sys_Init
=================
*/
void Sys_Init( void ) {
	if(consoleLog != NULL)
		common->Printf("Logging console output to %s/dhewm3log.txt\n", Sys_SavePath());

	Posix_InitConsoleInput();
	com_pid.SetInteger( getpid() );
	common->Printf( "pid: %d\n", com_pid.GetInteger() );
	common->Printf( "%d MB System Memory\n", Sys_GetSystemRam() );
}

/*
===============
Sys_Shutdown
===============
*/
void Sys_Shutdown( void ) {
	for ( int i = 0; i < COMMAND_HISTORY; i++ ) {
		history[ i ].Clear();
	}
}

/*
================
Sys_ShowConsole
================
*/
void Sys_ShowConsole( int visLevel, bool quitOnClose ) { }

// ---------------------------------------------------------------------------

ID_TIME_T Sys_FileTimeStamp(FILE * fp) {
	struct stat st;
	fstat(fileno(fp), &st);
	return st.st_mtime;
}

/*
================
Sys_LockMemory
================
*/
bool Sys_LockMemory( void *ptr, int bytes ) {
	return true;
}

/*
================
Sys_UnlockMemory
================
*/
bool Sys_UnlockMemory( void *ptr, int bytes ) {
	return true;
}

/*
================
Sys_SetPhysicalWorkMemory
================
*/
void Sys_SetPhysicalWorkMemory( int minBytes, int maxBytes ) {
	common->DPrintf( "TODO: Sys_SetPhysicalWorkMemory\n" );
}

/*
===========
Sys_GetDriveFreeSpace
return in MegaBytes
===========
*/
int Sys_GetDriveFreeSpace( const char *path ) {
	common->DPrintf( "TODO: Sys_GetDriveFreeSpace\n" );
	return 1000 * 1024;
}

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
/*
================
Sys_GetSystemRam
returns in megabytes. Apple's is in sys/eacp/Platform-Apple.mm, the page's in
sys/web/web_main.cpp.
================
*/
int Sys_GetSystemRam( void ) {
	long count = sysconf( _SC_PHYS_PAGES );
	long pageSize = sysconf( _SC_PAGE_SIZE );

	if ( count == -1 || pageSize == -1 ) {
		return 1024;
	}

	int mb = (int)( (double)count * (double)pageSize / ( 1024 * 1024 ) );
	// round to the nearest 16Mb
	return ( mb + 8 ) & ~15;
}
#endif

// ---------- Time Stuff -------------

// D3_CpuPause() abstracts a CPU pause instruction, to make busy waits a bit less power-hungry
// (code taken from Yamagi Quake II)
#if defined(__GNUC__)
  #if (__i386 || __x86_64__)
    #define D3_CpuPause() asm volatile("pause")
  #elif defined(__aarch64__) || (defined(__ARM_ARCH) && __ARM_ARCH >= 7) || defined(__ARM_ARCH_6K__)
    #define D3_CpuPause() asm volatile("yield")
  #elif defined(__riscv) && __riscv_xlen == 64
    #define D3_CpuPause() asm volatile(".insn i 0x0F, 0, x0, x0, 0x010");
  #endif
#endif

#if !defined(D3_CpuPause) && !defined(__EMSCRIPTEN__) // the web never busy-waits, see Sys_SleepUntilPrecise
  #warning "No D3_CpuPause implementation for this platform/architecture! Will busy-wait sometimes!"
  // TODO: something that prevents the loop from being optimized away?
  //#define D3_CpuPause()
#endif


#ifdef __APPLE__
  static mach_timespec_t first;
#else
  static struct timespec first;

  #ifdef _POSIX_MONOTONIC_CLOCK
    #define D3_GETTIME_CLOCK CLOCK_MONOTONIC
  #else
    #define D3_GETTIME_CLOCK CLOCK_REALTIME
  #endif
#endif

static size_t pauseLoopsPer5usec = 100; // set in initTime()

static void Posix_InitTime() {
#ifdef __APPLE__
	// OSX didn't have clock_gettime() until recently, so use Mach's clock_get_time()
	// instead. fortunately its mach_timespec_t seems identical to POSIX struct timespec
	// so lots of code can be shared
	clock_serv_t cclock;
	mach_timespec_t now;

	host_get_clock_service(mach_host_self(), SYSTEM_CLOCK, &cclock);
	clock_get_time(cclock, &now);
	mach_port_deallocate(mach_task_self(), cclock);

#else // not __APPLE__ - other Unix-likes will hopefully support clock_gettime()
	struct timespec now;
	clock_gettime(D3_GETTIME_CLOCK, &now);
#endif

	long nsec = now.tv_nsec;
	long long sec = now.tv_sec;
	// set back first by 1.5ms so neither Sys_MillisecondsPrecise() nor Sys_Milliseconds()
	// (which calls Sys_MillisecondsPrecise()) will ever return 0 or even a negative value
	nsec -= 1500000;
	if(nsec < 0)
	{
		nsec += 1000000000ll; // 1s in ns => definitely positive now
		--sec;
	}

	first.tv_sec = sec;
	first.tv_nsec = nsec;

	double before = Sys_MillisecondsPrecise();
	for ( int i=0; i<1000; ++i ) {
		// volatile so the call doesn't get optimized away
		volatile double x = Sys_MillisecondsPrecise();
		(void)x;
	}
	double after = Sys_MillisecondsPrecise();
	double callDiff = after - before;

#ifdef D3_CpuPause
	// figure out how long D3_CpuPause() instructions take
	before = Sys_MillisecondsPrecise();
	for( int i=0; i < 1000000; ++i ) {
		// call it 4 times per loop, so the ratio between pause and loop-instructions is better
		D3_CpuPause(); D3_CpuPause(); D3_CpuPause(); D3_CpuPause();
	}
	after = Sys_MillisecondsPrecise();
	double diff = after - before;
	double onePauseIterTime = diff / 1000000.0;
	if ( onePauseIterTime > 0.00000001 ) {
		double loopsPer10usec = 0.005 / onePauseIterTime;
		pauseLoopsPer5usec = loopsPer10usec;
		printf( "Posix_InitTime(): A call to Sys_MillisecondsPrecise() takes about %g nsec; 1mio pause loops took %g ms => pauseLoopsPer5usec = %zd\n",
		        callDiff*1000.0, diff, pauseLoopsPer5usec );
		if ( pauseLoopsPer5usec == 0 )
			pauseLoopsPer5usec = 1;
	} else {
		assert( 0 && "apparently 1mio pause loops are so fast we can't even measure it?!" );
		pauseLoopsPer5usec = 1000000;
	}
	// Note: Due to CPU frequency scaling this is not super precise, but it should be within
	//   an order of magnitude of the real current value, I think, which should suffice for our purposes
#else
	printf( "Posix_InitTime(): A call to Sys_MillisecondsPrecise() takes about %g nsecs\n", callDiff*1000.0 );
#endif
}

/*
=======================
Sys_MillisecondsPrecise
=======================
*/
double Sys_MillisecondsPrecise() {
#ifdef __APPLE__
	// OSX didn't have clock_gettime() until recently, so use Mach's clock_get_time()
	// instead. fortunately its mach_timespec_t seems identical to POSIX struct timespec
	// so lots of code can be shared
	clock_serv_t cclock;
	mach_timespec_t now;

	host_get_clock_service(mach_host_self(), SYSTEM_CLOCK, &cclock);
	clock_get_time(cclock, &now);
	mach_port_deallocate(mach_task_self(), cclock);

#else // not __APPLE__ - other Unix-likes will hopefully support clock_gettime()
	struct timespec now;
	clock_gettime(D3_GETTIME_CLOCK, &now);
#endif

	long long sec = now.tv_sec - first.tv_sec;
	long nsec = now.tv_nsec - first.tv_nsec;

	double ret = sec * 1000.0;
	ret += double(nsec) * 0.000001;
	return ret;
}



/*
=====================
Sys_SleepUntilPrecise
=====================
*/
void Sys_SleepUntilPrecise( double targetTimeMS ) {
#ifdef __EMSCRIPTEN__
	// The page's one thread is the browser's: sleeping would freeze the page
	// (Emscripten's usleep is a busy loop), and requestAnimationFrame is what
	// paces the frame. Callers in a loop re-read the clock, so they still end.
	(void)targetTimeMS;
	return;
#endif

	double msec = targetTimeMS - Sys_MillisecondsPrecise();
	if ( msec < 0.01 ) // don't bother for less than 10usec
		return;

	// at least on Linux, usleep() is pretty precise, so use it for everything but the last 100usec (*micro*seconds)
	// if it isn't on other platforms, set a different value here with an #ifdef
	static const double sleepThreshold = 0.100;

	if ( msec > sleepThreshold ) {
		useconds_t usec = (msec - sleepThreshold) * 1000.0;
		// yes, usleep() is deprecated, I don't care, nanosleep() is more painful to use
		usleep( usec );
	}

	// wait for the remaining time with a busy loop, as that has higher precision
	do {
#ifdef D3_CpuPause
		for ( size_t i=0; i < pauseLoopsPer5usec; ++i ) {
			// call it 4 times per loop, so the ratio between pause and loop-instructions is better
			D3_CpuPause(); D3_CpuPause(); D3_CpuPause(); D3_CpuPause();
		}
#endif

		msec = targetTimeMS - Sys_MillisecondsPrecise();
	} while ( msec >= 0.01 );
}

// ----------- lots of signal handling stuff ------------

static const int   crashSigs[]     = {  SIGILL,   SIGABRT,   SIGFPE,   SIGSEGV };
static const char* crashSigNames[] = { "SIGILL", "SIGABRT", "SIGFPE", "SIGSEGV" };

#if ( defined(__linux__) && defined(__GLIBC__) ) || defined(__FreeBSD__) || (defined(__APPLE__) && !defined(OSX_TIGER))
  #define D3_HAVE_BACKTRACE
  #include <execinfo.h>
#endif

// unlike Sys_Printf() this doesn't call tty_Hide(); and tty_Show();
// to minimize interaction with broken dhewm3 state
// (but unlike regular printf() it'll also write to dhewm3log.txt)
static void CrashPrintf(const char* msg, ...)
{
	va_list argptr;
	va_start( argptr, msg );
	Sys_VPrintf( msg, argptr );
	va_end( argptr );
}

static void signalhandlerCrash(int sig)
{
	const char* name = "";
	for(int i=0; i<sizeof(crashSigs)/sizeof(crashSigs[0]); ++i) {
		if(crashSigs[i] == sig)
			name = crashSigNames[i];
	}

	// TODO: should probably use a custom print function around write(STDERR_FILENO, ...)
	//       because printf() could allocate which is not good if processes state is fscked
	//       (could use backtrace_symbols_fd() then)
	CrashPrintf("\n\nLooks like %s crashed with signal %s (%d) - sorry!\n", ENGINE_VERSION, name, sig);

#if defined(D3_HAVE_BACKTRACE)
	// this is partly based on Yamagi Quake II code
	void* array[128];
	int size = backtrace(array, sizeof(array)/sizeof(array[0]));
	char** strings = backtrace_symbols(array, size);

	CrashPrintf("\nBacktrace:\n");

	for(int i = 0; i < size; i++) {
		CrashPrintf("  %s\n", strings[i]);
	}

	free(strings);

#else
	CrashPrintf("(No Backtrace on this platform)\n");
#endif

	fflush(stdout);
	if(consoleLog != NULL) {
		fflush(consoleLog);
		// TODO: fclose(consoleLog); ?
		//       consoleLog = NULL;
	}

	raise(sig); // pass it on to system
}

static bool disableTTYinput = false;

static void signalhandlerConsoleStuff(int sig)
{
	if(sig == SIGTTIN) {
		// we get this if dhewm3 was started in foreground, then put to sleep with ctrl-z
		// and afterwards set to background..
		// as it's in background now, disable console input
		// (if someone uses fg afterwards that's their problem, this is already obscure enough)
		if(tty_enabled) {
			Sys_Printf( "Sent to background, disabling terminal support.\n" );
			in_tty.SetBool( false );
			tty_enabled = false;

			tcsetattr(0, TCSADRAIN, &tty_tc);

			// Note: this is only about TTY input, we'll still print to stdout
			// (which, I think, is normal for processes running in the background)
		}
	}

	// apparently we get SIGTTOU from tcsetattr() in Posix_InitConsoleInput()
	// so we'll handle the disabling console there (it checks for disableTTYinput)

	disableTTYinput = true;
}

static void installSigHandler(int sig, int flags, void (*handler)(int))
{
	struct sigaction sigact = {};
	sigact.sa_handler = handler;
	sigemptyset(&sigact.sa_mask);
	sigact.sa_flags = flags;
	sigaction(sig, &sigact, NULL);
}

void Posix_InitSignalHandlers( void )
{
	Posix_InitTime(); // the base time for Sys_MillisecondsPrecise() should be set very early

#ifdef __EMSCRIPTEN__
	// A page has no signals to catch, and a log file in its in-memory file
	// system would be memory nobody can read: the console is the browser's.
	return;
#endif

	for(int i=0; i<sizeof(crashSigs)/sizeof(crashSigs[0]); ++i)
	{
		installSigHandler(crashSigs[i], SA_RESTART|SA_RESETHAND, signalhandlerCrash);
	}

	installSigHandler(SIGTTIN, 0, signalhandlerConsoleStuff);
	installSigHandler(SIGTTOU, 0, signalhandlerConsoleStuff);

	// this is also a good place to open dhewm3log.txt for Sys_VPrintf()

	// can't use idStr here and thus can't use Sys_GetPath(PATH_SAVE) => Sys_SavePath()
	const char* savePath = Sys_SavePath();
	size_t savePathLen = strlen(savePath);
	if(savePathLen > 0 && savePathLen < PATH_MAX) {
		char logPath[PATH_MAX] = {};
		if(savePath[savePathLen-1] == '/') {
			--savePathLen;
		}
		memcpy(logPath, savePath, savePathLen);
		logPath[savePathLen] = '\0';
		if(!eacp::Files::createDirectories(logPath)) {
			printf("WARNING: Couldn't create save path '%s'!\n", logPath);
			return;
		}
		char logFileName[PATH_MAX] = {};
		int fullLogLen = snprintf(logFileName, sizeof(logFileName), "%s/dhewm3log.txt", logPath);
		// cast to size_t which is unsigned and would get really big if fullLogLen < 0 (=> error in snprintf())
		if((size_t)fullLogLen >= sizeof(logFileName)) {
			printf("WARNING: Couldn't create dhewm3log.txt at '%s' because its length would be '%d' which is > PATH_MAX (%zd) or < 0!\n",
			       logPath, fullLogLen, (size_t)PATH_MAX);
			return;
		}
		struct stat buf;
		if(stat(logFileName, &buf) == 0) {
			// logfile exists, rename to dhewm3log-old.txt
			char oldLogFileName[PATH_MAX] = {};
			if((size_t)snprintf(oldLogFileName, sizeof(oldLogFileName), "%s/dhewm3log-old.txt", logPath) < sizeof(logFileName))
			{
				rename(logFileName, oldLogFileName);
			}
		}
		consoleLog = fopen(logFileName, "w");
		if(consoleLog == NULL) {
			printf("WARNING: Couldn't open/create '%s', error was: %d (%s)\n", logFileName, errno, strerror(errno));
		} else {
			time_t tt = time(NULL);
			const struct tm* tms = localtime(&tt);
			char timeStr[64] = {};
			strftime(timeStr, sizeof(timeStr), "%F %H:%M:%S", tms);
			fprintf(consoleLog, "Opened this log at %s\n", timeStr);
		}

	} else {
		printf("WARNING: Sys_SavePath() returned path with invalid length '%zd'!\n", savePathLen);
	}
}

// ----------- signal handling stuff done ------------

/*
===============
Posix_InitConsoleInput
===============
*/
void Posix_InitConsoleInput( void ) {
	struct termios tc;

	common->StartupVariable( "in_tty", false );

#ifdef __EMSCRIPTEN__
	// Emscripten's stdin claims to be a terminal, and reading it in a page
	// opens window.prompt().
	in_tty.SetBool( false );
	return;
#endif

	if ( in_tty.GetBool() ) {
		if ( isatty( STDIN_FILENO ) != 1 ) {
			Sys_Printf( "terminal support disabled: stdin is not a tty\n" );
			in_tty.SetBool( false );
			return;
		}
		if ( tcgetattr( 0, &tty_tc ) == -1 ) {
			Sys_Printf( "tcgetattr failed. disabling terminal support: %s\n", strerror( errno ) );
			in_tty.SetBool( false );
			return;
		}
		// make the input non blocking
		if ( fcntl( STDIN_FILENO, F_SETFL, fcntl( STDIN_FILENO, F_GETFL, 0 ) | O_NONBLOCK ) == -1 ) {
			Sys_Printf( "fcntl STDIN non blocking failed.  disabling terminal support: %s\n", strerror( errno ) );
			in_tty.SetBool( false );
			return;
		}
		tc = tty_tc;
		/*
		  ECHO: don't echo input characters
		  ICANON: enable canonical mode.  This  enables  the  special
			characters  EOF,  EOL,  EOL2, ERASE, KILL, REPRINT,
			STATUS, and WERASE, and buffers by lines.
		  ISIG: when any of the characters  INTR,  QUIT,  SUSP,  or
			DSUSP are received, generate the corresponding signal
		*/
		tc.c_lflag &= ~(ECHO | ICANON);
		/*
		  ISTRIP strip off bit 8
		  INPCK enable input parity checking
		*/
		tc.c_iflag &= ~(ISTRIP | INPCK);
		tc.c_cc[VMIN] = 1;
		tc.c_cc[VTIME] = 0;
		if ( tcsetattr( 0, TCSADRAIN, &tc ) == -1 ) {
			if(disableTTYinput) {
				// got SIGTTOU => running in the background (started with `./dhewm3 &` or similar)
				// so we shouldn't take any console input
				Sys_Printf( "Running in background, disabling terminal support.\n" );
				in_tty.SetBool( false );
				return;
			} else {
				Sys_Printf( "tcsetattr failed: %s (%d)\n", strerror( errno ), errno );
				Sys_Printf( "terminal support may not work correctly. Use +set in_tty 0 to disable it\n" );
			}
		}
#if 0
		// make the output non blocking
		if ( fcntl( STDOUT_FILENO, F_SETFL, fcntl( STDOUT_FILENO, F_GETFL, 0 ) | O_NONBLOCK ) == -1 ) {
			Sys_Printf( "fcntl STDOUT non blocking failed: %s\n", strerror( errno ) );
		}
#endif
		tty_enabled = true;
		// check the terminal type for the supported ones
		char *term = getenv( "TERM" );
		if ( term ) {
			if ( strcmp( term, "linux" ) != 0 && strcmp( term, "xterm" ) != 0
			     && idStr::Cmpn( term, "xterm-", 6 ) != 0 && strcmp( term, "screen" ) != 0) {
				Sys_Printf( "WARNING: terminal type '%s' is unknown. terminal support may not work correctly\n", term );
			}
		}
		Sys_Printf( "terminal support enabled ( use +set in_tty 0 to disable )\n" );
	} else {
		Sys_Printf( "terminal support disabled\n" );
	}
}

/*
================
terminal support utilities
================
*/

void tty_Del() {
	putchar('\b');
	putchar(' ');
	putchar('\b');
}

void tty_Left() {
	putchar('\b');
}

void tty_Right() {
	putchar(27);
	putchar('[');
	putchar('C');
}

// clear the display of the line currently edited
// bring cursor back to beginning of line
void tty_Hide() {
	int len, buf_len;
	if ( !tty_enabled ) {
		return;
	}
	if ( input_hide ) {
		input_hide++;
		return;
	}
	// clear after cursor
	len = strlen( input_field.GetBuffer() ) - input_field.GetCursor();
	while ( len > 0 ) {
		tty_Right();
		len--;
	}
	buf_len = strlen( input_field.GetBuffer() );
	while ( buf_len > 0 ) {
		tty_Del();
		buf_len--;
	}
	input_hide++;
}

// show the current line
void tty_Show() {
	//	int i;
	if ( !tty_enabled ) {
		return;
	}
	assert( input_hide > 0 );
	input_hide--;
	if ( input_hide == 0 ) {
		char *buf = input_field.GetBuffer();
		// DG: it happened (not sure how) that len became very big,
		//     most likely because of an overflow (underflow?) so I made it signed
		int len = strlen(buf);
		if ( len < 1 )
			return;

		len = write( STDOUT_FILENO, buf, len );
		if ( len < 1 )
			return;

		len -= input_field.GetCursor();
		while ( len > 0 ) {
			tty_Left();
			len--;
		}
	}
}

void tty_FlushIn() {
  int key;
  while ( ( key = getchar() ) != EOF ) {
	  Sys_Printf( "'%d' ", key );
  }
  Sys_Printf( "\n" );
}

/*
================
Sys_ConsoleInput
Checks for a complete line of text typed in at the console.
Return NULL if a complete line is not ready.
================
*/
char *Sys_ConsoleInput( void ) {
#ifdef __EMSCRIPTEN__
	return NULL; // no stdin in a page (see Posix_InitConsoleInput)
#endif

	if ( tty_enabled ) {
		int	key;
		bool	hidden = false;
		while ( ( key = getchar() ) != EOF ) {
			if ( !hidden ) {
				tty_Hide();
				hidden = true;
			}
			switch ( key ) {
			case 1:
				input_field.SetCursor( 0 );
				break;
			case 5:
				input_field.SetCursor( strlen( input_field.GetBuffer() ) );
				break;
			case 127:
			case 8:
				input_field.CharEvent( K_BACKSPACE );
				break;
			case '\n':
				idStr::Copynz( input_ret, input_field.GetBuffer(), sizeof( input_ret ) );
				assert( hidden );
				tty_Show();
				putchar(key);
				input_field.Clear();
				if ( history_count < COMMAND_HISTORY ) {
					history[ history_count ] = input_ret;
					history_count++;
				} else {
					history[ history_start ] = input_ret;
					history_start++;
					history_start %= COMMAND_HISTORY;
				}
				history_current = 0;
				return input_ret;
			case '\t':
				input_field.AutoComplete();
				break;
			case 27: {
				// enter escape sequence mode
				if ( ( key = getchar() ) == EOF ) {
					Sys_Printf( "dropping sequence: '27' " );
					tty_FlushIn();
					assert( hidden );
					tty_Show();
					return NULL;
				}
				switch ( key ) {
				case 79:
					if ( ( key = getchar() ) == EOF ) {
						Sys_Printf( "dropping sequence: '27' '79' " );
						tty_FlushIn();
						assert( hidden );
						tty_Show();
						return NULL;
					}
					switch ( key ) {
					case 72:
						// xterm only
						input_field.SetCursor( 0 );
						break;
					case 70:
						// xterm only
						input_field.SetCursor( strlen( input_field.GetBuffer() ) );
						break;
					default:
						Sys_Printf( "dropping sequence: '27' '79' '%d' ", key );
						tty_FlushIn();
						assert( hidden );
						tty_Show();
						return NULL;
					}
					break;
				case 91: {
					if ( ( key = getchar() ) == EOF ) {
						Sys_Printf( "dropping sequence: '27' '91' " );
						tty_FlushIn();
						assert( hidden );
						tty_Show();
						return NULL;
					}
					switch ( key ) {
					case 49: {
						if ( ( key = getchar() ) == EOF  || key != 126 ) {
							Sys_Printf( "dropping sequence: '27' '91' '49' '%d' ", key );
							tty_FlushIn();
							assert( hidden );
							tty_Show();
							return NULL;
						}
						// only screen and linux terms
						input_field.SetCursor( 0 );
						break;
					}
					case 50: {
						if ( ( key = getchar() ) == EOF || key != 126 ) {
							Sys_Printf( "dropping sequence: '27' '91' '50' '%d' ", key );
							tty_FlushIn();
							assert( hidden );
							tty_Show();
							return NULL;
						}
						// all terms
						input_field.KeyDownEvent( K_INS );
						break;
					}
					case 52: {
						if ( ( key = getchar() ) == EOF || key != 126 ) {
							Sys_Printf( "dropping sequence: '27' '91' '52' '%d' ", key );
							tty_FlushIn();
							assert( hidden );
							tty_Show();
							return NULL;
						}
						// only screen and linux terms
						input_field.SetCursor( strlen( input_field.GetBuffer() ) );
						break;
					}
					case 51: {
						if ( ( key = getchar() ) == EOF ) {
							Sys_Printf( "dropping sequence: '27' '91' '51' " );
							tty_FlushIn();
							assert( hidden );
							tty_Show();
							return NULL;
						}
						if ( key == 126 ) {
							input_field.KeyDownEvent( K_DEL );
							break;
						}
						Sys_Printf( "dropping sequence: '27' '91' '51' '%d'", key );
						tty_FlushIn();
						assert( hidden );
						tty_Show();
						return NULL;
					}
					case 65:
					case 66: {
						// history
						if ( history_current == 0 ) {
							history_backup = input_field;
						}
						if ( key == 65 ) {
							// up
							history_current++;
						} else {
							// down
							history_current--;
						}
						// history_current cycle:
						// 0: current edit
						// 1 .. Min( COMMAND_HISTORY, history_count ): back in history
						if ( history_current < 0 ) {
							history_current = Min( COMMAND_HISTORY, history_count );
						} else {
							history_current %= Min( COMMAND_HISTORY, history_count ) + 1;
						}
						int index = -1;
						if ( history_current == 0 ) {
							input_field = history_backup;
						} else {
							index = history_start + Min( COMMAND_HISTORY, history_count ) - history_current;
							index %= COMMAND_HISTORY;
							assert( index >= 0 && index < COMMAND_HISTORY );
							input_field.SetBuffer( history[ index ] );
						}
						assert( hidden );
						tty_Show();
						return NULL;
					}
					case 67:
						input_field.KeyDownEvent( K_RIGHTARROW );
						break;
					case 68:
						input_field.KeyDownEvent( K_LEFTARROW );
						break;
					default:
						Sys_Printf( "dropping sequence: '27' '91' '%d' ", key );
						tty_FlushIn();
						assert( hidden );
						tty_Show();
						return NULL;
					}
					break;
				}
				default:
					Sys_Printf( "dropping sequence: '27' '%d' ", key );
					tty_FlushIn();
					assert( hidden );
					tty_Show();
					return NULL;
				}
				break;
			}
			default:
				if ( key >= ' ' ) {
					input_field.CharEvent( key );
					break;
				}
				Sys_Printf( "dropping sequence: '%d' ", key );
				tty_FlushIn();
				assert( hidden );
				tty_Show();
				return NULL;
			}
		}
		if ( hidden ) {
			tty_Show();
		}
		return NULL;
	} else {
		// disabled on OSX. works fine from a terminal, but launching from Finder is causing trouble
		// I'm pretty sure it could be re-enabled if needed, and just handling the Finder failure case right (TTimo)
#ifndef MACOS_X
		// no terminal support - read only complete lines
		int				len;
		fd_set			fdset;
		struct timeval	timeout;

		FD_ZERO( &fdset );
		FD_SET( STDIN_FILENO, &fdset );
		timeout.tv_sec = 0;
		timeout.tv_usec = 0;
		if ( select( 1, &fdset, NULL, NULL, &timeout ) == -1 || !FD_ISSET( 0, &fdset ) ) {
			return NULL;
		}

		len = read( 0, input_ret, sizeof( input_ret ) );
		if ( len == 0 ) {
			// EOF
			return NULL;
		}

		if ( len < 1 ) {
			Sys_Printf( "read failed: %s\n", strerror( errno ) );	// something bad happened, cancel this line and print an error
			return NULL;
		}

		if ( len == sizeof( input_ret ) ) {
			Sys_Printf( "read overflow\n" );	// things are likely to break, as input will be cut into pieces
		}

		input_ret[ len-1 ] = '\0';		// rip off the \n and terminate
		return input_ret;
#endif
	}
	return NULL;
}

/*
===============
low level output
===============
*/

void Sys_VPrintf( const char *msg, va_list arg ) {
	// gonna use arg twice, so copy it
	va_list arg2;
	va_copy(arg2, arg);

	// first print to stdout()
	vprintf(msg, arg2);

	va_end(arg2); // arg2 is not needed anymore

	// then print to the log, if any
	if(consoleLog != NULL)
	{
		vfprintf(consoleLog, msg, arg);
	}
}

void Sys_DebugPrintf( const char *fmt, ... ) {
	va_list argptr;

	tty_Hide();
	va_start( argptr, fmt );
	Sys_VPrintf( fmt, argptr );
	va_end( argptr );
	tty_Show();
}

void Sys_DebugVPrintf( const char *fmt, va_list arg ) {
	tty_Hide();
	Sys_VPrintf( fmt, arg );
	tty_Show();
}

void Sys_Printf(const char *msg, ...) {
	va_list argptr;
	tty_Hide();
	va_start( argptr, msg );
	Sys_VPrintf( msg, argptr );
	va_end( argptr );
	tty_Show();
}

/*
================
Sys_Error
================
*/
void Sys_Error(const char *error, ...) {
	va_list argptr;
	char text[4096];

	va_start( argptr, error );
	idStr::vsnPrintf( text, sizeof( text ), error, argptr );
	va_end( argptr );

	Sys_Printf( "Sys_Error: %s\n", text );

	Sys_ShowFatalError( text );

	Posix_Exit( EXIT_FAILURE );
}
