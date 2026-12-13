/*
===========================================================================

dhewm3 - sound output device for the software mixer

This file is part of dhewm3, a Doom 3 source port, and is distributed under
the terms of the GNU General Public License, version 3 or (at your option)
any later version. See COPYING.txt.

===========================================================================
*/

#ifndef __SND_OUTPUT_H__
#define __SND_OUTPUT_H__

/*
===============================================================================

	idSoundOutput - where the software mixer's blocks go.

	This is the whole seam between the engine's sound code and the audio
	device library: the engine includes only this header, and exactly one
	source file (snd_makeasound.cpp) implements it. Nothing here names a library type, so the engine side does
	not see MakeASound, miniaudio or C++20 library headers.

	Threading model:

	  The mixer runs on the engine's async tic (idCommonLocal::Async, 60 Hz,
	  under the engine's critical section) and pushes finished blocks of
	  44.1 kHz audio with Write(). The device's callback runs on the audio
	  thread and only pops finished frames out of a wait-free single-producer
	  single-consumer queue. The callback never takes a lock, never decodes and
	  never allocates.

	  Open / Close / device enumeration / PollNotifications: main thread.
	  FramesWanted / Write: the mixing thread (one at a time).

	Sample format: Write() takes interleaved float frames at 44100 Hz in Doom 3's
	mixing scale (+-32768 is full scale), with NumChannels() channels per frame.
	The output converts to the device's scale, clamps, and resamples if the device
	runs at another rate.

===============================================================================
*/

class idSoundOutput {
public:
	// constexpr: implicitly inline from C++17, so std::min( x, MAX_CHANNELS ),
	// which binds a reference, needs no out-of-line definition at -O0

	// the rate the engine mixes at
	static constexpr int MIX_RATE = 44100;
	static constexpr int MAX_CHANNELS = 6;

	// what to ask the device for
	struct openParms_t {
		const char *	deviceName;		// NULL, "" or "default" for the system default
		int				numChannels;	// 2 or 6; may get 2 if the device has fewer
		int				sampleRate;		// 0: ask for 44100 (the device layer converts if
										// needed), -1: the device's own rate (we resample),
										// otherwise that rate
		int				blockSize;		// frames per device callback to ask for
	};

	// implemented by the backend; never returns NULL. log receives one line of
	// text (no trailing newline) per message, always on the main thread.
	typedef void			( *logFunc_t )( const char *line );
	static idSoundOutput *	Create( logFunc_t log );

	virtual					~idSoundOutput() {}

	// main thread. Opens and starts the stream. Returns false if no device
	// could be opened (the engine then runs silent).
	virtual bool			Open( const openParms_t &parms ) = 0;
	virtual void			Close() = 0;
	virtual bool			IsOpen() const = 0;

	// valid while open
	virtual int				NumChannels() const = 0;		// what Write() takes per frame
	virtual int				DeviceSampleRate() const = 0;	// what the stream runs at
	virtual int				DeviceBlockSize() const = 0;
	virtual int				LatencyFrames() const = 0;		// device + route latency, device frames
	virtual bool			IsResampling() const = 0;		// true if we resample 44.1 kHz ourselves
	virtual const char *	DeviceName() const = 0;
	virtual const char *	BackendName() const = 0;		// "Core Audio", "WASAPI", ...

	// main thread. Refreshes the list of output devices.
	virtual void			EnumerateDevices() = 0;
	virtual int				NumDevices() const = 0;
	virtual const char *	DeviceNameAt( int index ) const = 0;
	virtual const char *	DefaultDeviceName() const = 0;

	// main thread. Device events since the last call (stopped / restarted by the
	// OS, rerouted ...), as one line of text each; returns the number written.
	virtual int				PollNotifications( char lines[][128], int maxLines ) = 0;

	// mixing thread. How many 44.1 kHz frames the mixer should produce now to
	// keep about aheadMs of audio queued. When the device has stopped pulling
	// (unplugged, never started), this paces by the wall clock instead and the
	// frames are dropped, so the game's sound clock keeps running.
	virtual int				FramesWanted( int aheadMs ) = 0;

	// mixing thread. Queues numFrames interleaved 44.1 kHz frames.
	virtual void			Write( const float *frames, int numFrames ) = 0;

	// statistics, any thread
	virtual int				UnderrunCount() const = 0;
	virtual int				DroppedFrames() const = 0;
};

#endif // !__SND_OUTPUT_H__
