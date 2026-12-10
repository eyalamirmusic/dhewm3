/*
===========================================================================

dhewm3 - sound output through MakeASound

This file is part of dhewm3, a Doom 3 source port, and is distributed under
the terms of the GNU General Public License, version 3 or (at your option)
any later version. See COPYING.txt.

The only file that includes MakeASound (https://github.com/eyalamirmusic/MakeASound,
MIT). It implements idSoundOutput (snd_output.h) on MakeASound's DeviceManager
and is built only with DHEWM3_SOUND_BACKEND=MakeASound. It deliberately
includes no engine header: everything the engine needs goes through the plain
interface in snd_output.h.

===========================================================================
*/

#include "sound/snd_output.h"

#include <MakeASound/MakeASound.h>
#include <MakeASound/Realtime/SPSCQueue.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <string>
#include <vector>

namespace
{

// One frame of the finished mix, at the device's rate. Sized for 5.1 so the
// queue does not depend on the speaker setup.
struct OutputFrame
{
	float s[idSoundOutput::MAX_CHANNELS];
};

// The queue's capacity in device frames. It only has to hold the mix-ahead
// target (clamped to MAX_AHEAD_MS) plus the block that tops it up, at the
// highest rate a stream is opened at.
constexpr int MAX_AHEAD_MS = 250;
constexpr int MAX_DEVICE_RATE = 192000;
constexpr std::size_t QUEUE_FRAMES = MAX_DEVICE_RATE * MAX_AHEAD_MS / 1000 + 4096;

// The device counts as stalled when its callback has not pulled anything for
// this long (unplugged, being re-opened, never started); the mixer is then paced
// by the wall clock so the game's sound clock does not freeze.
constexpr int STALL_MS = 250;

constexpr float MIX_TO_DEVICE = 1.0f / 32768.0f;

double NowMs()
{
	using namespace std::chrono;
	return duration<double, std::milli>( steady_clock::now().time_since_epoch() ).count();
}

bool SameName( const std::string &a, const char *b )
{
	if ( a.size() != std::strlen( b ) ) {
		return false;
	}
	for ( std::size_t i = 0; i < a.size(); i++ ) {
		auto ca = (unsigned char)a[i];
		auto cb = (unsigned char)b[i];
		if ( ca >= 'A' && ca <= 'Z' ) ca += 'a' - 'A';
		if ( cb >= 'A' && cb <= 'Z' ) cb += 'a' - 'A';
		if ( ca != cb ) {
			return false;
		}
	}
	return true;
}

bool IsDefaultName( const char *name )
{
	return name == nullptr || name[0] == '\0' || SameName( "default", name );
}

idSoundOutput::logFunc_t logFunc = nullptr;

void Log( const char *fmt, ... )
{
	char line[512];
	va_list ap;
	va_start( ap, fmt );
	std::vsnprintf( line, sizeof( line ), fmt, ap );
	va_end( ap );
	if ( logFunc ) {
		logFunc( line );
	} else {
		std::fprintf( stderr, "%s\n", line );
	}
}

const char *NotificationText( MakeASound::DeviceNotification n )
{
	using MakeASound::DeviceNotification;
	switch ( n ) {
		case DeviceNotification::Started:			return "the device (re)started";
		case DeviceNotification::Stopped:			return "the device was stopped by the system, re-opening it";
		case DeviceNotification::Rerouted:			return "the output was rerouted";
		case DeviceNotification::InterruptionBegan:	return "an interruption began";
		case DeviceNotification::InterruptionEnded:	return "the interruption ended";
		case DeviceNotification::Unlocked:			return "the audio session was unlocked";
	}
	return "unknown device notification";
}

/*
===============================================================================

	idSoundOutputMakeASound

===============================================================================
*/
class idSoundOutputMakeASound final : public idSoundOutput {
public:
	idSoundOutputMakeASound();
	~idSoundOutputMakeASound() override;

	bool			Open( const openParms_t &parms ) override;
	void			Close() override;
	bool			IsOpen() const override { return open; }

	int				NumChannels() const override { return mixChannels; }
	int				DeviceSampleRate() const override { return deviceRate; }
	int				DeviceBlockSize() const override;
	int				LatencyFrames() const override;
	bool			IsResampling() const override { return resampling; }
	const char *	DeviceName() const override { return deviceName.c_str(); }
	const char *	BackendName() const override { return backendName.c_str(); }

	void			EnumerateDevices() override;
	int				NumDevices() const override { return (int)deviceNames.size(); }
	const char *	DeviceNameAt( int index ) const override;
	const char *	DefaultDeviceName() const override { return defaultDeviceName.c_str(); }

	int				PollNotifications( char lines[][128], int maxLines ) override;

	int				FramesWanted( int aheadMs ) override;
	void			Write( const float *frames, int numFrames ) override;

	int				UnderrunCount() const override { return underruns.load( std::memory_order_relaxed ); }
	int				DroppedFrames() const override { return dropped.load( std::memory_order_relaxed ); }

private:
	// the audio thread's half, and the only member function that runs there
	void			Render( MakeASound::AudioCallbackInfo &info );

	void			Push( const float *frame );
	bool			EnsureManager();

	std::unique_ptr<MakeASound::DeviceManager>	devices;

	// what crosses to the audio thread: finished frames at the device's rate
	MakeASound::SPSCQueue<OutputFrame, QUEUE_FRAMES> queue;

	std::atomic<long long>	consumedFrames { 0 };	// written by the callback only
	std::atomic<int>		underruns { 0 };
	std::atomic<int>		dropped { 0 };
	std::atomic<bool>		primed { false };		// the producer has pushed something

	bool			open = false;
	int				mixChannels = 2;		// per frame in Write() and in the queue
	int				streamChannels = 2;		// what the stream was opened with
	int				deviceRate = MIX_RATE;
	bool			resampling = false;
	std::string		deviceName;
	std::string		backendName;

	std::vector<std::string>	deviceNames;
	std::string		defaultDeviceName;

	// stall detection and wall-clock pacing (mixing thread)
	long long		lastConsumed = 0;
	double			lastProgressMs = 0.0;
	double			lastPaceMs = 0.0;
	double			virtualFill = 0.0;		// 44.1 kHz frames "queued" while stalled
	bool			stalled = false;

	// 44.1 kHz -> device rate, 4-point cubic Hermite; only when the stream
	// did not open at 44.1 kHz. Phase and history carry across blocks.
	double			resampleStep = 1.0;
	double			resamplePhase = 0.0;
	float			history[4][MAX_CHANNELS] = {};
};

idSoundOutputMakeASound::idSoundOutputMakeASound() = default;

idSoundOutputMakeASound::~idSoundOutputMakeASound()
{
	Close();
}

bool idSoundOutputMakeASound::EnsureManager()
{
	if ( devices ) {
		return true;
	}
	try {
		devices = std::make_unique<MakeASound::DeviceManager>();
		backendName = MakeASound::getBackendName( devices->getBackend() );
		return true;
	} catch ( const std::exception &e ) {
		Log( "MakeASound: could not create the device manager: %s", e.what() );
	} catch ( ... ) {
		Log( "MakeASound: could not create the device manager" );
	}
	return false;
}

void idSoundOutputMakeASound::EnumerateDevices()
{
	deviceNames.clear();
	defaultDeviceName.clear();

	if ( !EnsureManager() ) {
		return;
	}
	try {
		for ( const auto &d : devices->getDevices() ) {
			if ( d.outputChannels > 0 && !d.name.empty() ) {
				deviceNames.push_back( d.name );
			}
		}
		auto def = devices->getDefaultOutputDevice();
		if ( def.isValid() ) {
			defaultDeviceName = def.name;
		}
	} catch ( ... ) {
		// a machine whose enumeration fails just lists nothing
	}
}

const char *idSoundOutputMakeASound::DeviceNameAt( int index ) const
{
	if ( index < 0 || index >= (int)deviceNames.size() ) {
		return "";
	}
	return deviceNames[index].c_str();
}

bool idSoundOutputMakeASound::Open( const openParms_t &parms )
{
	Close();

	if ( !EnsureManager() ) {
		return false;
	}

	try {
		// pick the device: by name if one is asked for and present, else the default
		MakeASound::DeviceInfo output;
		bool found = false;

		if ( !IsDefaultName( parms.deviceName ) ) {
			for ( const auto &d : devices->getDevices() ) {
				if ( d.outputChannels > 0 && SameName( d.name, parms.deviceName ) ) {
					output = d;
					found = true;
					break;
				}
			}
			if ( !found ) {
				Log( "MakeASound: device '%s' not found, using the default device", parms.deviceName );
			}
		}
		if ( !found ) {
			output = devices->getDefaultOutputDevice();
		}
		if ( !output.isValid() || output.outputChannels <= 0 ) {
			Log( "MakeASound: no audio output device" );
			return false;
		}

		// 5.1 only if asked for and the device has the channels; the mixer then
		// writes Doom 3's speaker order (L R C LFE Ls Rs), which is also the
		// order WAVE / Core Audio / WASAPI use for 5.1
		mixChannels = ( parms.numChannels == 6 && output.outputChannels >= 6 ) ? 6 : 2;
		streamChannels = std::min( mixChannels, output.outputChannels );

		int rate = parms.sampleRate;
		if ( rate == 0 ) {
			rate = MIX_RATE;
		} else if ( rate < 0 ) {
			rate = output.currentSampleRate > 0 ? output.currentSampleRate : output.preferredSampleRate;
			if ( rate <= 0 ) {
				rate = MIX_RATE;
			}
		}
		rate = std::clamp( rate, 8000, MAX_DEVICE_RATE );

		// Built by hand rather than from getDefaultOutputConfig(), to choose the
		// device, the channel count and the rate. Output only, so no microphone
		// permission prompt.
		MakeASound::StreamConfig config;
		config.output = MakeASound::StreamParameters( output, false, streamChannels );
		config.sampleRate = rate;
		config.maxBlockSize = parms.blockSize > 0 ? parms.blockSize : 512;
		config.options = MakeASound::StreamOptions {};
		config.options->streamName = "dhewm3";

		// fresh state for the producer and the callback
		{
			OutputFrame f;
			while ( queue.pop( f ) ) {
			}
		}
		consumedFrames.store( 0 );
		primed.store( false );
		lastConsumed = 0;
		lastProgressMs = lastPaceMs = NowMs();
		virtualFill = 0.0;
		stalled = false;
		resamplePhase = 0.0;
		std::memset( history, 0, sizeof( history ) );

		devices->setAutoRecover( true );

		auto err = devices->start( config, [this]( MakeASound::AudioCallbackInfo &info ) { Render( info ); } );
		if ( err != MakeASound::Error::NoError ) {
			Log( "MakeASound: could not open '%s': %s", output.name.c_str(),
				MakeASound::getErrorMessage( err ).c_str() );
			return false;
		}

		deviceRate = devices->getStreamSampleRate();
		if ( deviceRate <= 0 ) {
			deviceRate = rate;
		}
		resampling = ( deviceRate != MIX_RATE );
		resampleStep = (double)MIX_RATE / (double)deviceRate;
		deviceName = output.name;
		open = true;
		return true;
	} catch ( const std::exception &e ) {
		Log( "MakeASound: could not open an audio device: %s", e.what() );
	} catch ( ... ) {
		Log( "MakeASound: could not open an audio device" );
	}
	return false;
}

void idSoundOutputMakeASound::Close()
{
	if ( devices ) {
		try {
			devices->stop();
		} catch ( ... ) {
		}
	}
	open = false;
}

int idSoundOutputMakeASound::DeviceBlockSize() const
{
	return ( open && devices ) ? devices->getStreamBlockSize() : 0;
}

int idSoundOutputMakeASound::LatencyFrames() const
{
	return ( open && devices ) ? devices->getStreamLatency() : 0;
}

int idSoundOutputMakeASound::PollNotifications( char lines[][128], int maxLines )
{
	if ( !devices ) {
		return 0;
	}
	int n = 0;
	for ( auto note : devices->drainNotifications() ) {
		if ( n < maxLines ) {
			std::snprintf( lines[n++], 128, "%s", NotificationText( note ) );
		}
	}
	return n;
}

/*
===================
FramesWanted

mixing thread
===================
*/
int idSoundOutputMakeASound::FramesWanted( int aheadMs )
{
	if ( !open ) {
		return 0;
	}

	double now = NowMs();

	long long consumed = consumedFrames.load( std::memory_order_acquire );
	if ( consumed != lastConsumed ) {
		lastConsumed = consumed;
		lastProgressMs = now;
	}

	bool wasStalled = stalled;
	stalled = ( now - lastProgressMs ) > STALL_MS;

	aheadMs = std::clamp( aheadMs, 5, MAX_AHEAD_MS );
	double target = aheadMs * ( MIX_RATE / 1000.0 );

	if ( stalled ) {
		// Pretend to be a device draining a queue at the wall clock's pace, so
		// the mixer keeps the same rhythm; what it mixes is dropped (see Write).
		if ( !wasStalled ) {
			lastPaceMs = now;
			virtualFill = target;
		}
		virtualFill -= ( now - lastPaceMs ) * ( MIX_RATE / 1000.0 );
		lastPaceMs = now;
		virtualFill = std::max( virtualFill, target - MIX_RATE );	// never more than a second at once
		return virtualFill < target ? (int)( target - virtualFill + 0.5 ) : 0;
	}

	// the producer's view of the fill: never below the truth, so a stale
	// reading can only make it wait a tic, not overrun
	auto used = (double)( QUEUE_FRAMES - queue.freeSlots() );
	double usedAt44k = used * MIX_RATE / deviceRate;

	return target > usedAt44k ? (int)( target - usedAt44k + 0.5 ) : 0;
}

void idSoundOutputMakeASound::Push( const float *frame )
{
	OutputFrame f;
	for ( int c = 0; c < MAX_CHANNELS; c++ ) {
		float v = c < mixChannels ? frame[c] * MIX_TO_DEVICE : 0.0f;
		f.s[c] = v < -1.0f ? -1.0f : ( v > 1.0f ? 1.0f : v );
	}
	if ( !queue.push( f ) ) {
		dropped.fetch_add( 1, std::memory_order_relaxed );
	}
}

/*
===================
Write

mixing thread
===================
*/
void idSoundOutputMakeASound::Write( const float *frames, int numFrames )
{
	if ( !open || numFrames <= 0 ) {
		return;
	}

	if ( stalled ) {
		// nobody is listening: keep the clock, not the audio, so a device that
		// comes back does not first play everything that was mixed meanwhile
		virtualFill += numFrames;
		dropped.fetch_add( numFrames, std::memory_order_relaxed );
		return;
	}

	primed.store( true, std::memory_order_relaxed );

	if ( !resampling ) {
		for ( int i = 0; i < numFrames; i++ ) {
			Push( frames + i * mixChannels );
		}
		return;
	}

	// cubic Hermite between history[1] and history[2]
	float out[MAX_CHANNELS];
	for ( int i = 0; i < numFrames; i++ ) {
		const float *in = frames + i * mixChannels;
		for ( int c = 0; c < mixChannels; c++ ) {
			history[0][c] = history[1][c];
			history[1][c] = history[2][c];
			history[2][c] = history[3][c];
			history[3][c] = in[c];
		}
		while ( resamplePhase < 1.0 ) {
			float t = (float)resamplePhase;
			for ( int c = 0; c < mixChannels; c++ ) {
				float y0 = history[0][c], y1 = history[1][c], y2 = history[2][c], y3 = history[3][c];
				float c1 = 0.5f * ( y2 - y0 );
				float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
				float c3 = 0.5f * ( y3 - y0 ) + 1.5f * ( y1 - y2 );
				out[c] = ( ( c3 * t + c2 ) * t + c1 ) * t + y1;
			}
			Push( out );
			resamplePhase += resampleStep;
		}
		resamplePhase -= 1.0;
	}
}

/*
===================
Render

The audio thread. Pops finished frames; a frame the producer has not made yet
is silence, which is what an underrun should sound like.
===================
*/
void idSoundOutputMakeASound::Render( MakeASound::AudioCallbackInfo &info )
{
	auto output = info.getOutput();
	int channels = output.getNumChannels();
	int n = output.getNumSamples();

	if ( channels <= 0 || n <= 0 ) {
		return;
	}

	float *ch[MAX_CHANNELS] = {};
	for ( int c = 0; c < channels && c < MAX_CHANNELS; c++ ) {
		ch[c] = output.getChannelPointer( c );
	}
	int usable = std::min( channels, MAX_CHANNELS );

	bool missing = false;
	for ( int i = 0; i < n; i++ ) {
		OutputFrame f;
		if ( !queue.pop( f ) ) {
			std::memset( &f, 0, sizeof( f ) );
			missing = true;
		}
		if ( usable == 1 ) {
			ch[0][i] = 0.5f * ( f.s[0] + f.s[1] );
		} else {
			for ( int c = 0; c < usable; c++ ) {
				ch[c][i] = f.s[c];
			}
		}
	}

	if ( missing && primed.load( std::memory_order_relaxed ) ) {
		underruns.fetch_add( 1, std::memory_order_relaxed );
	}

	consumedFrames.fetch_add( n, std::memory_order_release );
}

} // namespace

idSoundOutput *idSoundOutput::Create( logFunc_t log )
{
	logFunc = log;
	return new idSoundOutputMakeASound();
}
