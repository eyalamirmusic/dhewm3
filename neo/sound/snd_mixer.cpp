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
===============================================================================

	The software mixer backend (DHEWM3_SOUND_BACKEND=MakeASound).

	This is Doom 3's own software mixing path brought back: idSoundWorldLocal
	mixes every audible channel into 44.1 kHz blocks of MIXBUFFER_SAMPLES
	frames with the original CalcEars panning and the SIMD MixSound* routines,
	idSampleDecoder supplies every sample at 44.1 kHz (11 / 22 kHz samples are
	upsampled there, OGGs are decoded there), idSlowChannel does slow motion and
	DoEnviroSuit the enviro suit. New here: per-channel sends into a mono reverb
	bus played through idReverb (the software EAX reverb) with the map's .efx
	presets, a voice limit, and the output, which is idSoundOutput (snd_output.h).

	Threading: the mix runs on the engine's async tic, idCommonLocal::Async,
	60 times a second under the engine's critical section - the same lock that
	guards the emitters and channels when the game changes them. Each tic mixes
	as many whole blocks as it takes to keep s_mixAhead milliseconds queued in
	the output, whose device callback just drains finished frames. The callback
	takes no lock and never decodes or allocates; mixing from the callback
	instead (id's old OS X design, AsyncMix) would have to take the engine's
	critical section on the audio thread, which the main thread holds across
	whole level loads, and would run the Vorbis decoder and its allocations
	there too.

	The sound clock (idSoundSystemLocal::CurrentSoundTime) is the mix position:
	the start of the block that was mixed last, so a sound started now begins
	exactly at the next block (start44kHz = CurrentSoundTime + MIXBUFFER_SAMPLES),
	as in id's AsyncUpdate. It runs ahead of what is audible by the queue's depth.

===============================================================================
*/

// before the engine's headers, whose string function macros break libc++'s <cstring>
#include <algorithm>

#include "sys/platform.h"
#include "framework/Common.h"
#include "renderer/RenderWorld.h"

#include "sound/snd_local.h"
#include "sound/snd_output.h"

#ifndef D3_SOUND_SOFTWARE_MIXER
#error "snd_mixer.cpp is only built with DHEWM3_SOUND_BACKEND=MakeASound"
#endif

#ifdef __EMSCRIPTEN__
// In a page the mixer runs once an animation frame on the page's own thread
// (idCommonLocal::Frame), not on a 60Hz thread of its own, and a frame can be
// late - so it keeps more queued.
#define D3_DEFAULT_MIX_AHEAD "120"
#else
#define D3_DEFAULT_MIX_AHEAD "40"
#endif
idCVar idSoundSystemLocal::s_mixAhead( "s_mixAhead", D3_DEFAULT_MIX_AHEAD, CVAR_SOUND | CVAR_INTEGER | CVAR_ARCHIVE,
	"software mixer: how far ahead of the audio device to mix, in milliseconds (latency vs. robustness)", 10, 250 );
idCVar idSoundSystemLocal::s_maxVoices( "s_maxVoices", "128", CVAR_SOUND | CVAR_INTEGER | CVAR_ARCHIVE,
	"software mixer: most channels mixed at once; the quietest are dropped beyond that", 8, 1024 );
idCVar idSoundSystemLocal::s_deviceSampleRate( "s_deviceSampleRate", "0", CVAR_SOUND | CVAR_INTEGER | CVAR_ARCHIVE,
	"software mixer: 0 = open the device at 44100 Hz (the device layer converts if needed), "
	"-1 = at the device's own rate (dhewm3 resamples), otherwise that rate. Needs s_restart" );
idCVar idSoundSystemLocal::s_deviceBlockSize( "s_deviceBlockSize", "512", CVAR_SOUND | CVAR_INTEGER | CVAR_ARCHIVE,
	"software mixer: frames per audio device callback to ask for. Needs s_restart", 64, 4096 );

// the most blocks one tic mixes, if the tic thread was held up
static const int MAX_BLOCKS_PER_TIC = 32;

static void SoundOutputLog( const char *line ) {
	common->Printf( "%s\n", line );
}

/*
===============
idSoundSystemLocal::InitMixer

the backend part of Init()
===============
*/
void idSoundSystemLocal::InitMixer( void ) {
	output = NULL;
	nextMix44kHz = 0;
	numMixSpeakers = 2;
	reverbActive = false;
	reverbEffect = NULL;
	reverbEffectGeneration = -1;
	efxGeneration = 0;
	memset( reverbBus, 0, sizeof( reverbBus ) );
	memset( reverbOut, 0, sizeof( reverbOut ) );

	// the reverb is ours, so EFX presets are always available
	EFXAvailable = 1;
	useEFXReverb = s_useEAXReverb.GetBool();
	efxloaded = false;

	if ( s_noSound.GetBool() ) {
		common->Printf( "Sound disabled with s_noSound 1 !\n" );
		return;
	}

	idSampleDecoder::Init();
	soundCache = new idSoundCache();

	output = idSoundOutput::Create( SoundOutputLog );

	if ( !reverb.Init( PRIMARYFREQ ) ) {
		common->Warning( "Sound: could not initialize the reverb, EFX reverb disabled" );
		useEFXReverb = false;
	}
}

/*
===============
idSoundSystemLocal::ShutdownMixer

the backend part of Shutdown()
===============
*/
void idSoundSystemLocal::ShutdownMixer( void ) {
	if ( output ) {
		output->Close();
		delete output;
		output = NULL;
	}

	// destroy all the sounds
	delete soundCache;
	soundCache = NULL;

	reverb.Shutdown();
	reverbActive = false;
	reverbEffect = NULL;

	fxList.DeleteContents( true );

	idSampleDecoder::Shutdown();
}

/*
===============
idSoundSystemLocal::OpenOutput

from InitHW(), main thread
===============
*/
bool idSoundSystemLocal::OpenOutput( void ) {
	if ( output == NULL ) {
		return false;
	}

	idSoundOutput::openParms_t parms;
	parms.deviceName = s_device.GetString();
	parms.numChannels = s_numberOfSpeakers.GetInteger();
	parms.sampleRate = s_deviceSampleRate.GetInteger();
	parms.blockSize = s_deviceBlockSize.GetInteger();

	output->EnumerateDevices();
	for ( int i = 0; i < output->NumDevices(); i++ ) {
		const char *name = output->DeviceNameAt( i );
		common->Printf( "Sound: found device '%s'%s\n", name,
						idStr::Icmp( name, output->DefaultDeviceName() ) == 0 ? " (default)" : "" );
	}

	// the sound clock carries on from the wall clock it ran on while closed
	int now = GetCurrent44kHzTime();
	nextMix44kHz = ( now + 7 ) & ~7;	// 11 / 22 kHz samples expand in multiples of 4 (8 for stereo)
	CurrentSoundTime = nextMix44kHz - MIXBUFFER_SAMPLES;

	if ( !output->Open( parms ) ) {
		common->Printf( "Sound: could not open an audio device, sound disabled\n" );
		return false;
	}

	numMixSpeakers = output->NumChannels();

	common->Printf( "Sound: '%s' (%s), %d channels, %d Hz%s, %d frames per callback, %d frames latency\n",
					output->DeviceName(), output->BackendName(), numMixSpeakers, output->DeviceSampleRate(),
					output->IsResampling() ? " (resampled from 44100 Hz by dhewm3)" : "",
					output->DeviceBlockSize(), output->LatencyFrames() );

	reverb.Clear();
	reverbActive = false;
	reverbEffect = NULL;

	return true;
}

/*
===============
idSoundSystemLocal::CloseOutput

from ShutdownHW(), main thread, after the tic stopped mixing
===============
*/
void idSoundSystemLocal::CloseOutput( void ) {
	if ( output ) {
		output->Close();
	}
}

/*
===============
idSoundSystemLocal::CheckDeviceAndRecoverIfNeeded

Called every frame from the main thread. MakeASound re-opens a device the
system stopped (unplugged, sample rate changed, ...) by itself; this only
reports what happened.
===============
*/
bool idSoundSystemLocal::CheckDeviceAndRecoverIfNeeded() {
	if ( output == NULL ) {
		return true;
	}

	char lines[8][128];
	int n = output->PollNotifications( lines, 8 );
	for ( int i = 0; i < n; i++ ) {
		common->Printf( "Sound: %s\n", lines[i] );
	}

	return output->IsOpen();
}

/*
===================
idSoundSystemLocal::AsyncUpdate / AsyncUpdateWrite

Both mix ahead on the async tic: com_asyncSound 2's "update only ~10x a
second" was about how often OpenAL got updated, and the software mixer always
has to keep its queue filled.
===================
*/
int idSoundSystemLocal::AsyncUpdate( int inTime ) {
	return MixAhead( inTime );
}

int idSoundSystemLocal::AsyncUpdateWrite( int inTime ) {
	D3P_CPUSampleFn();
	return MixAhead( inTime );
}

/*
===================
idSoundSystemLocal::MixAhead

the async tic (or the main thread with com_asyncSound 0), under the critical section
===================
*/
int idSoundSystemLocal::MixAhead( int inTime ) {
	if ( !isInitialized || shutdown || output == NULL ) {
		return 0;
	}

	int wanted = output->FramesWanted( s_mixAhead.GetInteger() );
	int blocks = ( wanted + MIXBUFFER_SAMPLES - 1 ) / MIXBUFFER_SAMPLES;
	if ( blocks > MAX_BLOCKS_PER_TIC ) {
		blocks = MAX_BLOCKS_PER_TIC;
	}

	for ( int i = 0; i < blocks; i++ ) {
		MixBlock( numMixSpeakers );
	}

	soundStats.timeinprocess = Sys_Milliseconds() - inTime;
	return soundStats.timeinprocess;
}

/*
===================
idSoundSystemLocal::MixBlock
===================
*/
void idSoundSystemLocal::MixBlock( int numSpeakers ) {
	const int mixTime = nextMix44kHz;

	SIMDProcessor->Memset( finalMixBuffer, 0, MIXBUFFER_SAMPLES * sizeof( float ) * numSpeakers );

	soundStats.runs++;
	soundStats.activeSounds = 0;

	// let the active sound world mix all the channels in unless muted or avi demo recording
	if ( !muted && currentSoundWorld && !currentSoundWorld->fpa[0] ) {
		currentSoundWorld->MixLoop( mixTime, numSpeakers, finalMixBuffer );
	} else if ( reverbActive ) {
		// nothing feeds it while muted; don't let an old tail resume afterwards
		reverb.Clear();
		reverbActive = false;
		reverbEffect = NULL;
	}

	output->Write( finalMixBuffer, MIXBUFFER_SAMPLES );

	CurrentSoundTime = mixTime;
	nextMix44kHz = mixTime + MIXBUFFER_SAMPLES;

	// FIXME: like id's AsyncUpdate, sound time wrap-around (after ~13 hours) is not handled
}

/*
===================
idSoundSystemLocal::ProcessReverb

adds the reverb of this block's send bus to mixBuffer
===================
*/
void idSoundSystemLocal::ProcessReverb( float *mixBuffer, int numSpeakers ) {
	memset( reverbOut, 0, sizeof( reverbOut ) );
	reverb.Process( reverbBus, reverbOut[0], reverbOut[1], MIXBUFFER_SAMPLES );

	const float *l = reverbOut[0];
	const float *r = reverbOut[1];

	if ( numSpeakers == 6 ) {
		// the stereo reverb to the front and rear pairs, at equal power
		const float g = 0.70710678f;
		for ( int j = 0; j < MIXBUFFER_SAMPLES; j++ ) {
			mixBuffer[j*6+0] += l[j] * g;
			mixBuffer[j*6+1] += r[j] * g;
			mixBuffer[j*6+4] += l[j] * g;
			mixBuffer[j*6+5] += r[j] * g;
		}
	} else {
		for ( int j = 0; j < MIXBUFFER_SAMPLES; j++ ) {
			mixBuffer[j*2+0] += l[j];
			mixBuffer[j*2+1] += r[j];
		}
	}
}

//==============================================================================

/*
===================
idSoundWorldLocal::UpdateListenerReverb

Picks the reverb preset for the listener's area with the same lookup as the
OpenAL backend: the area number, then the area name, then "default". As there,
an area without a match keeps the preset that was playing.
===================
*/
void idSoundWorldLocal::UpdateListenerReverb( void ) {
	if ( !idSoundSystemLocal::useEFXReverb || !soundSystemLocal.efxloaded ) {
		listenerEffect = NULL;
		listenerEffectGeneration = soundSystemLocal.efxGeneration;
		listenerEffectArea = -2;
		return;
	}

	if ( listenerEffectGeneration != soundSystemLocal.efxGeneration ) {
		// presets were (re)loaded, the old one is gone
		listenerEffect = NULL;
		listenerEffectArea = -2;
		listenerEffectGeneration = soundSystemLocal.efxGeneration;
	}

	if ( listenerEffectArea == listenerArea && listenerEffectAreaName == listenerAreaName ) {
		return;
	}
	listenerEffectArea = listenerArea;
	listenerEffectAreaName = listenerAreaName;

	const idSoundEffect *effect = NULL;
	idStr s( listenerArea );

	bool found = soundSystemLocal.EFXDatabase.FindEffect( s, &effect );
	if ( !found ) {
		s = listenerAreaName;
		found = soundSystemLocal.EFXDatabase.FindEffect( s, &effect );
	}
	if ( !found ) {
		s = "default";
		found = soundSystemLocal.EFXDatabase.FindEffect( s, &effect );
	}

	if ( found && effect != listenerEffect ) {
		EFXprintf( "Switching to EFX '%s'\n", s.c_str() );
		listenerEffect = effect;
	}
}

/*
===================
idSoundWorldLocal::MixLoop

Sum all sound contributions into finalMixBuffer, an unclamped float buffer holding
all output channels.  MIXBUFFER_SAMPLES samples will be created, with each sample consisting
of 2 or 6 floats depending on numSpeakers.

this is normally called from the sound thread, but also from the main thread
for AVIdemo writing
===================
*/
typedef struct {
	idSoundEmitterLocal *	sound;
	idSoundChannel *		chan;
	channelVolume_t			cv;
} mixVoice_t;

static bool LouderVoice( const mixVoice_t &a, const mixVoice_t &b ) {
	return a.cv.volume > b.cv.volume;
}

void idSoundWorldLocal::MixLoop( int current44kHz, int numSpeakers, float *finalMixBuffer ) {
	// reused from block to block, so the mixer does not allocate once it has grown
	static idList<mixVoice_t> voices;

	// if noclip flying outside the world, leave silence
	if ( listenerArea == -1 ) {
		return;
	}

	// a paused world (the game, while the menu is up) is not mixed; UnPause()
	// moves its channels' start times on by the time it was paused
	if ( pause44kHz >= 0 ) {
		return;
	}

	//
	// the listener's reverb preset
	//
	UpdateListenerReverb();

	if ( listenerEffect == NULL ) {
		if ( soundSystemLocal.reverbActive ) {
			soundSystemLocal.reverb.Clear();
			soundSystemLocal.reverbActive = false;
			soundSystemLocal.reverbEffect = NULL;
		}
	} else {
		if ( soundSystemLocal.reverbEffect != listenerEffect || soundSystemLocal.reverbEffectGeneration != listenerEffectGeneration ) {
			// idReverb crossfades to the new preset by itself
			soundSystemLocal.reverb.SetParams( listenerEffect->params );
			soundSystemLocal.reverbEffect = listenerEffect;
			soundSystemLocal.reverbEffectGeneration = listenerEffectGeneration;
		}
		soundSystemLocal.reverbActive = true;
	}

	float reverbSendGain = 0.0f;
	if ( soundSystemLocal.reverbActive ) {
		memset( soundSystemLocal.reverbBus, 0, sizeof( soundSystemLocal.reverbBus ) );
		// the strength of the reverb, like the OpenAL backend's effect slot gain
		reverbSendGain = idMath::ClampFloat( 0.0f, 1.0f, soundSystemLocal.s_alReverbGain.GetFloat() );
	}

	//
	// collect the audible channels
	//
	voices.SetGranularity( 256 );
	voices.SetNum( 0, false );

	int first = 1, last = emitters.Num();

	// debugging option to mute all but a single soundEmitter
	if ( idSoundSystemLocal::s_singleEmitter.GetInteger() > 0 && idSoundSystemLocal::s_singleEmitter.GetInteger() < emitters.Num() ) {
		first = idSoundSystemLocal::s_singleEmitter.GetInteger();
		last = first + 1;
	}

	for ( int i = first; i < last; i++ ) {
		idSoundEmitterLocal *sound = emitters[i];

		// if no channels are active, do nothing
		if ( !sound || !sound->playing ) {
			continue;
		}
		// run through all the channels
		for ( int j = 0; j < SOUND_MAX_CHANNELS; j++ ) {
			idSoundChannel *chan = &sound->channels[j];

			// see if we have a sound triggered on this channel
			if ( !chan->triggerState ) {
				continue;
			}

			mixVoice_t v;
			if ( !CalcChannelVolume( sound, chan, current44kHz, v.cv ) ) {
				continue;
			}
			v.sound = sound;
			v.chan = chan;
			voices.Append( v );
		}
	}

	//
	// voice limit: the loudest s_maxVoices are mixed, the rest fade out over
	// this block (if they were audible in the last one) and then stay silent
	//
	int maxVoices = idSoundSystemLocal::s_maxVoices.GetInteger();
	if ( voices.Num() > maxVoices ) {
		std::sort( voices.Ptr(), voices.Ptr() + voices.Num(), LouderVoice );
	} else {
		maxVoices = voices.Num();
	}

	for ( int i = 0; i < voices.Num(); i++ ) {
		const mixVoice_t &v = voices[i];
		MixChannel( v.sound, v.chan, v.cv, current44kHz, numSpeakers, finalMixBuffer, reverbSendGain, i >= maxVoices );
	}

	if ( soundSystemLocal.reverbActive ) {
		soundSystemLocal.ProcessReverb( finalMixBuffer, numSpeakers );
	}

	if ( enviroSuitActive ) {
		soundSystemLocal.DoEnviroSuit( finalMixBuffer, MIXBUFFER_SAMPLES, numSpeakers );
	}
}

/*
===============
idSoundWorldLocal::MixChannel

Adds the contribution of a single sound channel to finalMixBuffer (and its
reverb send to the reverb bus): MIXBUFFER_SAMPLES samples starting at
current44kHz. This is the software branch of id's AddChannelContribution.

fadeOut: the voice limit dropped this channel; ramp it to silence over this
block if it was audible, and skip it otherwise.
===============
*/
void idSoundWorldLocal::MixChannel( idSoundEmitterLocal *sound, idSoundChannel *chan, const channelVolume_t &cv,
									int current44kHz, int numSpeakers, float *finalMixBuffer, float reverbSendGain, bool fadeOut ) {
	int j;
	const soundShaderParms_t *parms = &chan->parms;
	const idSoundSample *sample = cv.sample;
	const bool stereo = ( sample->objectInfo.nChannels == 2 );

	if ( fadeOut ) {
		bool audible = chan->lastReverbSend > 0.0f;
		for ( j = 0; j < 6; j++ ) {
			if ( chan->lastV[j] > 0.0f ) {
				audible = true;
			}
		}
		if ( !audible || chan->triggered ) {
			for ( j = 0; j < 6; j++ ) {
				chan->lastV[j] = 0.0f;
			}
			chan->lastReverbSend = 0.0f;
			chan->triggered = false;
			return;
		}
	}

	//
	// fetch the sound from the cache as 44kHz, 16 bit samples
	//
	int offset = current44kHz - chan->trigger44kHzTime;
	float inputSamples[MIXBUFFER_SAMPLES*2+16];
	float *alignedInputSamples = (float *) ( ( ( (intptr_t)inputSamples ) + 15 ) & ~15 );

	if ( slowmoActive && !chan->disallowSlow && !stereo ) {
		idSlowChannel slow = sound->GetSlowChannel( chan );

		slow.AttachSoundChannel( chan );
		slow.GatherChannelSamples( offset, MIXBUFFER_SAMPLES, alignedInputSamples );

		sound->SetSlowChannel( chan, slow );
	} else {
		// id's slow motion is mono only (it used to leave stereo samples silent);
		// stereo samples play at normal speed instead
		sound->ResetSlowChannel( chan );

		// if we are getting a stereo sample adjust accordingly
		if ( stereo ) {
			// we should probably check to make sure any looping is also to a stereo sample...
			chan->GatherChannelSamples( offset*2, MIXBUFFER_SAMPLES*2, alignedInputSamples );
		} else {
			chan->GatherChannelSamples( offset, MIXBUFFER_SAMPLES, alignedInputSamples );
		}
	}

	//
	// work out the left / right ear values
	//
	float ears[6];
	if ( fadeOut ) {
		for ( int i = 0 ; i < 6 ; i++ ) {
			ears[i] = 0.0f;
		}
	} else if ( cv.global || cv.omni ) {
		// same for all speakers
		for ( int i = 0 ; i < 6 ; i++ ) {
			ears[i] = idSoundSystemLocal::s_globalFraction.GetFloat() * cv.volume;
		}
		ears[3] = idSoundSystemLocal::s_subFraction.GetFloat() * cv.volume;		// subwoofer

	} else {
		CalcEars( numSpeakers, cv.originInMeters, listenerPos, listenerAxis, ears, cv.spatialize );

		for ( int i = 0 ; i < 6 ; i++ ) {
			ears[i] *= cv.volume;
		}
	}

	// if the mask is 0, it really means do every channel
	int mask = chan->soundShader->speakerMask;
	if ( !mask ) {
		mask = 255;
	}
	// cleared mask bits set the mix volume to zero
	for ( int i = 0 ; i < 6 ; i++ ) {
		if ( !(mask & ( 1 << i ) ) ) {
			ears[i] = 0;
		}
	}

	// if sounds are generally normalized, using a mixing volume over 1.0 will
	// almost always cause clipping noise.  If samples aren't normalized, there
	// is a good call to allow overvolumes
	if ( idSoundSystemLocal::s_clipVolumes.GetBool() && !( parms->soundShaderFlags & SSF_UNCLAMPED )  ) {
		for ( int i = 0 ; i < 6 ; i++ ) {
			if ( ears[i] > 1.0f ) {
				ears[i] = 1.0f;
			}
		}
	}

	// the reverb send: like the OpenAL backend's auxiliary send, the channel's
	// gain clamped to 1 (times the effect strength); not panned
	float send = fadeOut ? 0.0f : Min( cv.volume, 1.0f ) * reverbSendGain;

	// if this is the very first mixing block, start at the current volume
	// instead of fading in from whatever the channel played before
	// (id compared current44kHz with trigger44kHzTime, which misses looping
	// sounds started at a random offset)
	if ( chan->triggered ) {
		for ( j = 0 ; j < 6 ; j++ ) {
			chan->lastV[j] = ears[j];
		}
		chan->lastReverbSend = send;
		chan->triggered = false;
	}

	if ( numSpeakers == 6 ) {
		if ( !stereo ) {
			SIMDProcessor->MixSoundSixSpeakerMono( finalMixBuffer, alignedInputSamples, MIXBUFFER_SAMPLES, chan->lastV, ears );
		} else {
			SIMDProcessor->MixSoundSixSpeakerStereo( finalMixBuffer, alignedInputSamples, MIXBUFFER_SAMPLES, chan->lastV, ears );
		}
	} else {
		if ( !stereo ) {
			SIMDProcessor->MixSoundTwoSpeakerMono( finalMixBuffer, alignedInputSamples, MIXBUFFER_SAMPLES, chan->lastV, ears );
		} else {
			SIMDProcessor->MixSoundTwoSpeakerStereo( finalMixBuffer, alignedInputSamples, MIXBUFFER_SAMPLES, chan->lastV, ears );
		}
	}

	for ( j = 0 ; j < 6 ; j++ ) {
		chan->lastV[j] = ears[j];
	}

	// into the mono reverb bus, ramped over the block like the speaker gains
	if ( soundSystemLocal.reverbActive && ( send > 0.0f || chan->lastReverbSend > 0.0f ) ) {
		float *bus = soundSystemLocal.reverbBus;
		float g = chan->lastReverbSend;
		const float inc = ( send - g ) / MIXBUFFER_SAMPLES;

		if ( stereo ) {
			for ( j = 0; j < MIXBUFFER_SAMPLES; j++ ) {
				bus[j] += ( alignedInputSamples[j*2+0] + alignedInputSamples[j*2+1] ) * 0.5f * g;
				g += inc;
			}
		} else {
			for ( j = 0; j < MIXBUFFER_SAMPLES; j++ ) {
				bus[j] += alignedInputSamples[j] * g;
				g += inc;
			}
		}
	}
	chan->lastReverbSend = send;

	soundSystemLocal.soundStats.activeSounds++;
}
