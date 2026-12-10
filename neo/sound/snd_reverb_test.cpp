/*
===========================================================================

dhewm3 - reverb comparison test

Renders impulse responses of a set of EAX reverb presets through OpenAL
Soft's AL_EFFECT_EAXREVERB (on a loopback device, wet path only) and through
idReverb, and prints decay times, levels, early timing and stereo width side
by side. Optionally writes the IRs as WAV files.

Usage: reverbtest [-o <wav output dir>] [-r <sample rate>] [-p <preset name>]

Built only with -DDHEWM3_BUILD_REVERB_TEST=ON. Not part of the game.

This file is part of dhewm3 and is distributed under the terms of the GNU
General Public License, version 3 or (at your option) any later version.

===========================================================================
*/

#define AL_ALEXT_PROTOTYPES
#include <AL/al.h>
#include <AL/alc.h>
#include <AL/alext.h>
#include <AL/efx.h>
#include <AL/efx-presets.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <chrono>
#include <string>
#include <vector>

#include "sound/snd_reverb.h"

typedef std::vector<float> floatVec;

// Both renders run this long before the impulse, so start-up transients (such
// as OpenAL Soft fading a new effect's input in over its first block) are over.
static const int LEAD_IN = 8192;

static const double TEST_PI = 3.14159265358979323846;

struct preset_t {
	const char *				name;
	EFXEAXREVERBPROPERTIES		props;
};

// Standard presets from OpenAL's efx-presets.h; no Doom 3 .efx files were
// available on the machine this was written on. The selection covers short
// and long decays, low density, strong HF/LF ratios, panning and modulation.
static const preset_t presets[] = {
	{ "generic",			EFX_REVERB_PRESET_GENERIC },
	{ "paddedcell",			EFX_REVERB_PRESET_PADDEDCELL },
	{ "room",				EFX_REVERB_PRESET_ROOM },
	{ "bathroom",			EFX_REVERB_PRESET_BATHROOM },
	{ "stoneroom",			EFX_REVERB_PRESET_STONEROOM },
	{ "concerthall",		EFX_REVERB_PRESET_CONCERTHALL },
	{ "cave",				EFX_REVERB_PRESET_CAVE },
	{ "arena",				EFX_REVERB_PRESET_ARENA },
	{ "hangar",				EFX_REVERB_PRESET_HANGAR },
	{ "hallway",			EFX_REVERB_PRESET_HALLWAY },
	{ "sewerpipe",			EFX_REVERB_PRESET_SEWERPIPE },
	{ "underwater",			EFX_REVERB_PRESET_UNDERWATER },
	{ "dizzy",				EFX_REVERB_PRESET_DIZZY },
	{ "factory_hall",		EFX_REVERB_PRESET_FACTORY_HALL },
	{ "spacestation_hall",	EFX_REVERB_PRESET_SPACESTATION_HALL },
	{ "castle_alcove",		EFX_REVERB_PRESET_CASTLE_ALCOVE },
};

static idReverbParams ToParams( const EFXEAXREVERBPROPERTIES &e ) {
	idReverbParams p;
	p.density = e.flDensity;
	p.diffusion = e.flDiffusion;
	p.gain = e.flGain;
	p.gainHF = e.flGainHF;
	p.gainLF = e.flGainLF;
	p.decayTime = e.flDecayTime;
	p.decayHFRatio = e.flDecayHFRatio;
	p.decayLFRatio = e.flDecayLFRatio;
	p.reflectionsGain = e.flReflectionsGain;
	p.reflectionsDelay = e.flReflectionsDelay;
	p.lateReverbGain = e.flLateReverbGain;
	p.lateReverbDelay = e.flLateReverbDelay;
	for ( int i = 0; i < 3; i++ ) {
		p.reflectionsPan[i] = e.flReflectionsPan[i];
		p.lateReverbPan[i] = e.flLateReverbPan[i];
	}
	p.echoTime = e.flEchoTime;
	p.echoDepth = e.flEchoDepth;
	p.modulationTime = e.flModulationTime;
	p.modulationDepth = e.flModulationDepth;
	p.airAbsorptionGainHF = e.flAirAbsorptionGainHF;
	p.hfReference = e.flHFReference;
	p.lfReference = e.flLFReference;
	p.roomRolloffFactor = e.flRoomRolloffFactor;
	p.decayHFLimit = e.iDecayHFLimit != 0;
	p.Clamp();
	return p;
}

//===============================================================================
// OpenAL Soft reference
//===============================================================================

static ALCdevice *	alDevice;
static ALCcontext *	alContext;

static bool OpenALInit( int rate ) {
	if ( !alcIsExtensionPresent( NULL, "ALC_SOFT_loopback" ) ) {
		fprintf( stderr, "ALC_SOFT_loopback not supported\n" );
		return false;
	}
	alDevice = alcLoopbackOpenDeviceSOFT( NULL );
	if ( !alDevice ) {
		fprintf( stderr, "alcLoopbackOpenDeviceSOFT failed\n" );
		return false;
	}
	if ( !alcIsRenderFormatSupportedSOFT( alDevice, rate, ALC_STEREO_SOFT, ALC_FLOAT_SOFT ) ) {
		fprintf( stderr, "float stereo loopback at %d Hz not supported\n", rate );
		return false;
	}
	const bool outputMode = alcIsExtensionPresent( alDevice, "ALC_SOFT_output_mode" ) != ALC_FALSE;
	std::vector<ALCint> attrs;
	attrs.push_back( ALC_FORMAT_CHANNELS_SOFT ); attrs.push_back( ALC_STEREO_SOFT );
	attrs.push_back( ALC_FORMAT_TYPE_SOFT ); attrs.push_back( ALC_FLOAT_SOFT );
	attrs.push_back( ALC_FREQUENCY ); attrs.push_back( rate );
	attrs.push_back( ALC_HRTF_SOFT ); attrs.push_back( ALC_FALSE );
	attrs.push_back( ALC_MAX_AUXILIARY_SENDS ); attrs.push_back( 1 );
	if ( outputMode ) {
		// plain stereo panning, as a normal stereo device gets by default
		attrs.push_back( ALC_OUTPUT_MODE_SOFT ); attrs.push_back( ALC_STEREO_BASIC_SOFT );
	}
	attrs.push_back( 0 );
	alContext = alcCreateContext( alDevice, attrs.data() );
	if ( !alContext || !alcMakeContextCurrent( alContext ) ) {
		fprintf( stderr, "could not create the loopback context\n" );
		return false;
	}
	if ( !alcIsExtensionPresent( alDevice, "ALC_EXT_EFX" ) ) {
		fprintf( stderr, "ALC_EXT_EFX not supported\n" );
		return false;
	}
	printf( "OpenAL: %s %s\n", alGetString( AL_RENDERER ), alGetString( AL_VERSION ) );
	return true;
}

static void OpenALShutdown() {
	alcMakeContextCurrent( NULL );
	if ( alContext ) {
		alcDestroyContext( alContext );
	}
	if ( alDevice ) {
		alcCloseDevice( alDevice );
	}
}

static void SetALEffect( ALuint effect, const idReverbParams &p ) {
	alEffecti( effect, AL_EFFECT_TYPE, AL_EFFECT_EAXREVERB );
	alEffectf( effect, AL_EAXREVERB_DENSITY, p.density );
	alEffectf( effect, AL_EAXREVERB_DIFFUSION, p.diffusion );
	alEffectf( effect, AL_EAXREVERB_GAIN, p.gain );
	alEffectf( effect, AL_EAXREVERB_GAINHF, p.gainHF );
	alEffectf( effect, AL_EAXREVERB_GAINLF, p.gainLF );
	alEffectf( effect, AL_EAXREVERB_DECAY_TIME, p.decayTime );
	alEffectf( effect, AL_EAXREVERB_DECAY_HFRATIO, p.decayHFRatio );
	alEffectf( effect, AL_EAXREVERB_DECAY_LFRATIO, p.decayLFRatio );
	alEffectf( effect, AL_EAXREVERB_REFLECTIONS_GAIN, p.reflectionsGain );
	alEffectf( effect, AL_EAXREVERB_REFLECTIONS_DELAY, p.reflectionsDelay );
	alEffectfv( effect, AL_EAXREVERB_REFLECTIONS_PAN, p.reflectionsPan );
	alEffectf( effect, AL_EAXREVERB_LATE_REVERB_GAIN, p.lateReverbGain );
	alEffectf( effect, AL_EAXREVERB_LATE_REVERB_DELAY, p.lateReverbDelay );
	alEffectfv( effect, AL_EAXREVERB_LATE_REVERB_PAN, p.lateReverbPan );
	alEffectf( effect, AL_EAXREVERB_ECHO_TIME, p.echoTime );
	alEffectf( effect, AL_EAXREVERB_ECHO_DEPTH, p.echoDepth );
	alEffectf( effect, AL_EAXREVERB_MODULATION_TIME, p.modulationTime );
	alEffectf( effect, AL_EAXREVERB_MODULATION_DEPTH, p.modulationDepth );
	alEffectf( effect, AL_EAXREVERB_AIR_ABSORPTION_GAINHF, p.airAbsorptionGainHF );
	alEffectf( effect, AL_EAXREVERB_HFREFERENCE, p.hfReference );
	alEffectf( effect, AL_EAXREVERB_LFREFERENCE, p.lfReference );
	alEffectf( effect, AL_EAXREVERB_ROOM_ROLLOFF_FACTOR, p.roomRolloffFactor );
	alEffecti( effect, AL_EAXREVERB_DECAY_HFLIMIT, p.decayHFLimit ? AL_TRUE : AL_FALSE );
}

/*
Plays a one-sample impulse from a source at the listener with a radius, so it
has full spread (omnidirectional - what a mono send models), with the dry path
muted and one send into an aux slot holding the reverb.
*/
static bool RenderOpenAL( const idReverbParams &p, int frames, floatVec &L, floatVec &R ) {
	alGetError();
	ALuint effect = 0, slot = 0, filter = 0, buf = 0, src = 0;
	alGenEffects( 1, &effect );
	SetALEffect( effect, p );
	alGenAuxiliaryEffectSlots( 1, &slot );
	alAuxiliaryEffectSloti( slot, AL_EFFECTSLOT_EFFECT, (ALint)effect );
	alAuxiliaryEffectSlotf( slot, AL_EFFECTSLOT_GAIN, 1.0f );

	alGenFilters( 1, &filter );
	alFilteri( filter, AL_FILTER_TYPE, AL_FILTER_LOWPASS );
	alFilterf( filter, AL_LOWPASS_GAIN, 0.0f );
	alFilterf( filter, AL_LOWPASS_GAINHF, 1.0f );

	floatVec impulse( LEAD_IN + 256, 0.0f );
	impulse[LEAD_IN] = 1.0f;
	alGenBuffers( 1, &buf );
	ALCint rate = 0;
	alcGetIntegerv( alDevice, ALC_FREQUENCY, 1, &rate );
	alBufferData( buf, AL_FORMAT_MONO_FLOAT32, impulse.data(), (ALsizei)( impulse.size() * sizeof( float ) ), rate );

	alDistanceModel( AL_NONE );
	alGenSources( 1, &src );
	alSourcei( src, AL_SOURCE_RELATIVE, AL_TRUE );
	alSource3f( src, AL_POSITION, 0.0f, 0.0f, 0.0f );
	alSourcef( src, AL_SOURCE_RADIUS, 1.0f );
	alSourcef( src, AL_AIR_ABSORPTION_FACTOR, 0.0f );
	alSourcef( src, AL_ROOM_ROLLOFF_FACTOR, 0.0f );
	alSourcei( src, AL_DIRECT_FILTER, (ALint)filter );
	alSource3i( src, AL_AUXILIARY_SEND_FILTER, (ALint)slot, 0, AL_FILTER_NULL );
	alSourcei( src, AL_BUFFER, (ALint)buf );
	if ( alGetError() != AL_NO_ERROR ) {
		fprintf( stderr, "OpenAL setup failed\n" );
		return false;
	}
	alSourcePlay( src );

	const int total = frames + LEAD_IN;
	L.assign( total, 0.0f );
	R.assign( total, 0.0f );
	const int block = 512;
	floatVec tmp( block * 2 );
	for ( int pos = 0; pos < total; pos += block ) {
		const int n = total - pos < block ? total - pos : block;
		alcRenderSamplesSOFT( alDevice, tmp.data(), n );
		for ( int i = 0; i < n; i++ ) {
			L[pos + i] = tmp[i * 2 + 0];
			R[pos + i] = tmp[i * 2 + 1];
		}
	}
	L.erase( L.begin(), L.begin() + LEAD_IN );
	R.erase( R.begin(), R.begin() + LEAD_IN );

	alSourceStop( src );
	alSourcei( src, AL_BUFFER, 0 );
	alDeleteSources( 1, &src );
	alDeleteBuffers( 1, &buf );
	alDeleteFilters( 1, &filter );
	alAuxiliaryEffectSloti( slot, AL_EFFECTSLOT_EFFECT, AL_EFFECT_NULL );
	alDeleteAuxiliaryEffectSlots( 1, &slot );
	alDeleteEffects( 1, &effect );
	return alGetError() == AL_NO_ERROR;
}

//===============================================================================
// ours
//===============================================================================

static void RenderOurs( const idReverbParams &p, int rate, int frames, floatVec &L, floatVec &R ) {
	idReverb rev;
	rev.Init( rate );
	rev.SetParams( p );
	const int total = frames + LEAD_IN;
	L.assign( total, 0.0f );
	R.assign( total, 0.0f );
	floatVec in( total, 0.0f );
	in[LEAD_IN] = 1.0f;
	const int block = 512;
	for ( int pos = 0; pos < total; pos += block ) {
		const int n = total - pos < block ? total - pos : block;
		rev.Process( &in[pos], &L[pos], &R[pos], n );
	}
	L.erase( L.begin(), L.begin() + LEAD_IN );
	R.erase( R.begin(), R.begin() + LEAD_IN );
}

//===============================================================================
// analysis
//===============================================================================

struct bandpass_t {
	double b0, b1, b2, a1, a2;
	double z1, z2;
	void Set( double f0, double rate, double q ) {
		const double w0 = 2.0 * TEST_PI * f0 / rate;
		const double alpha = sin( w0 ) / ( 2.0 * q );
		const double a0 = 1.0 + alpha;
		b0 = alpha / a0;
		b1 = 0.0;
		b2 = -alpha / a0;
		a1 = -2.0 * cos( w0 ) / a0;
		a2 = ( 1.0 - alpha ) / a0;
		z1 = z2 = 0.0;
	}
	double Run( double x ) {
		const double y = x * b0 + z1;
		z1 = x * b1 - y * a1 + z2;
		z2 = x * b2 - y * a2;
		return y;
	}
};

// octave band (two cascaded 2nd-order band-passes)
static void BandFilter( const floatVec &in, floatVec &out, double f0, double rate ) {
	bandpass_t a, b;
	a.Set( f0, rate, 1.414 );
	b.Set( f0, rate, 1.414 );
	out.resize( in.size() );
	for ( size_t i = 0; i < in.size(); i++ ) {
		out[i] = (float)b.Run( a.Run( in[i] ) );
	}
}

// Schroeder backward integration of L^2 + R^2, in dB re. total
static void EnergyDecay( const floatVec &L, const floatVec &R, std::vector<double> &edc ) {
	const size_t n = L.size();
	edc.assign( n, 0.0 );
	double acc = 0.0;
	for ( size_t i = n; i-- > 0; ) {
		acc += (double)L[i] * L[i] + (double)R[i] * R[i];
		edc[i] = acc;
	}
	const double total = edc[0] > 0.0 ? edc[0] : 1e-30;
	for ( size_t i = 0; i < n; i++ ) {
		edc[i] = 10.0 * log10( edc[i] / total + 1e-30 );
	}
}

// RT60 from a line fit to the EDC between -5 dB and -35 dB (T30), or -25 dB
// (T20) if the curve doesn't get that low
static double RT60( const std::vector<double> &edc, double rate, bool *usedT20 ) {
	double hi = -5.0, lo = -35.0;
	if ( edc.back() > lo + 3.0 ) {
		lo = -25.0;
		if ( usedT20 ) {
			*usedT20 = true;
		}
	}
	double sx = 0, sy = 0, sxx = 0, sxy = 0;
	int cnt = 0;
	for ( size_t i = 0; i < edc.size(); i++ ) {
		if ( edc[i] <= hi && edc[i] >= lo ) {
			const double t = i / rate;
			sx += t; sy += edc[i]; sxx += t * t; sxy += t * edc[i];
			cnt++;
		}
		if ( edc[i] < lo ) {
			break;
		}
	}
	if ( cnt < 10 ) {
		return 0.0;
	}
	const double slope = ( cnt * sxy - sx * sy ) / ( cnt * sxx - sx * sx );
	return slope < 0.0 ? -60.0 / slope : 0.0;
}

struct metrics_t {
	double	rt60, rt60Low, rt60Mid, rt60High;
	double	levelDb, earlyDb, lateDb;
	double	onsetMs, peakMs;
	double	iacc, lateIacc, lrDb;
	double	edcAt[6];
};

static const double EDC_TIMES[6] = { 0.05, 0.1, 0.25, 0.5, 1.0, 2.0 };

static double Energy( const floatVec &x, size_t from, size_t to ) {
	double e = 0.0;
	for ( size_t i = from; i < to && i < x.size(); i++ ) {
		e += (double)x[i] * x[i];
	}
	return e;
}

static double DB( double e ) { return 10.0 * log10( e + 1e-30 ); }

static metrics_t Analyze( const floatVec &L, const floatVec &R, int rate ) {
	metrics_t m;
	memset( &m, 0, sizeof( m ) );
	std::vector<double> edc;
	EnergyDecay( L, R, edc );
	m.rt60 = RT60( edc, rate, NULL );
	for ( int i = 0; i < 6; i++ ) {
		const size_t idx = (size_t)( EDC_TIMES[i] * rate );
		m.edcAt[i] = idx < edc.size() ? edc[idx] : -999.0;
	}

	const double bands[3] = { 250.0, 1000.0, 4000.0 };
	double *outs[3] = { &m.rt60Low, &m.rt60Mid, &m.rt60High };
	for ( int b = 0; b < 3; b++ ) {
		floatVec bl, br;
		BandFilter( L, bl, bands[b], rate );
		BandFilter( R, br, bands[b], rate );
		std::vector<double> bedc;
		EnergyDecay( bl, br, bedc );
		*outs[b] = RT60( bedc, rate, NULL );
	}

	// onset: first sample within 40 dB of the peak
	double peak = 0.0;
	size_t peakIdx = 0;
	for ( size_t i = 0; i < L.size(); i++ ) {
		const double a = fabs( L[i] ) > fabs( R[i] ) ? fabs( L[i] ) : fabs( R[i] );
		if ( a > peak ) {
			peak = a;
			peakIdx = i;
		}
	}
	size_t onset = 0;
	for ( size_t i = 0; i < L.size(); i++ ) {
		if ( fabs( L[i] ) > peak * 0.01 || fabs( R[i] ) > peak * 0.01 ) {
			onset = i;
			break;
		}
	}
	m.onsetMs = onset * 1000.0 / rate;
	m.peakMs = peakIdx * 1000.0 / rate;

	const size_t n = L.size();
	const double eL = Energy( L, 0, n ), eR = Energy( R, 0, n );
	m.levelDb = DB( eL + eR );
	const size_t split = onset + (size_t)( 0.05 * rate );
	m.earlyDb = DB( Energy( L, 0, split ) + Energy( R, 0, split ) );
	m.lateDb = DB( Energy( L, split, n ) + Energy( R, split, n ) );
	m.lrDb = DB( eL ) - DB( eR );

	double lr = 0.0, lrLate = 0.0, lLate = 0.0, rLate = 0.0;
	for ( size_t i = 0; i < n; i++ ) {
		lr += (double)L[i] * R[i];
		if ( i >= split ) {
			lrLate += (double)L[i] * R[i];
			lLate += (double)L[i] * L[i];
			rLate += (double)R[i] * R[i];
		}
	}
	m.iacc = lr / sqrt( eL * eR + 1e-30 );
	m.lateIacc = lrLate / sqrt( lLate * rLate + 1e-30 );
	return m;
}

static double Pct( double a, double b ) {
	return a != 0.0 ? ( b - a ) / a * 100.0 : 0.0;
}

static void PrintComparison( const char *name, const metrics_t &a, const metrics_t &o ) {
	printf( "\n=== %s ===\n", name );
	printf( "  %-22s %10s %10s %10s\n", "metric", "OpenAL", "ours", "diff" );
	printf( "  %-22s %10.3f %10.3f %+9.1f%%\n", "RT60 broadband (s)", a.rt60, o.rt60, Pct( a.rt60, o.rt60 ) );
	printf( "  %-22s %10.3f %10.3f %+9.1f%%\n", "RT60 250 Hz (s)", a.rt60Low, o.rt60Low, Pct( a.rt60Low, o.rt60Low ) );
	printf( "  %-22s %10.3f %10.3f %+9.1f%%\n", "RT60 1 kHz (s)", a.rt60Mid, o.rt60Mid, Pct( a.rt60Mid, o.rt60Mid ) );
	printf( "  %-22s %10.3f %10.3f %+9.1f%%\n", "RT60 4 kHz (s)", a.rt60High, o.rt60High, Pct( a.rt60High, o.rt60High ) );
	printf( "  %-22s %10.2f %10.2f %+9.2f dB\n", "total level (dB)", a.levelDb, o.levelDb, o.levelDb - a.levelDb );
	printf( "  %-22s %10.2f %10.2f %+9.2f dB\n", "early 50ms (dB)", a.earlyDb, o.earlyDb, o.earlyDb - a.earlyDb );
	printf( "  %-22s %10.2f %10.2f %+9.2f dB\n", "late (dB)", a.lateDb, o.lateDb, o.lateDb - a.lateDb );
	printf( "  %-22s %10.2f %10.2f %+9.2f ms\n", "onset (ms)", a.onsetMs, o.onsetMs, o.onsetMs - a.onsetMs );
	printf( "  %-22s %10.2f %10.2f %+9.2f ms\n", "peak (ms)", a.peakMs, o.peakMs, o.peakMs - a.peakMs );
	printf( "  %-22s %10.3f %10.3f %+10.3f\n", "L/R corr (all)", a.iacc, o.iacc, o.iacc - a.iacc );
	printf( "  %-22s %10.3f %10.3f %+10.3f\n", "L/R corr (late)", a.lateIacc, o.lateIacc, o.lateIacc - a.lateIacc );
	printf( "  %-22s %10.2f %10.2f %+9.2f dB\n", "L-R balance (dB)", a.lrDb, o.lrDb, o.lrDb - a.lrDb );
	for ( int i = 0; i < 6; i++ ) {
		char label[64];
		snprintf( label, sizeof( label ), "EDC @ %4.0f ms (dB)", EDC_TIMES[i] * 1000.0 );
		if ( a.edcAt[i] > -900.0 && o.edcAt[i] > -900.0 ) {
			printf( "  %-22s %10.2f %10.2f %+9.2f dB\n", label, a.edcAt[i], o.edcAt[i], o.edcAt[i] - a.edcAt[i] );
		}
	}
}

//===============================================================================
// WAV output
//===============================================================================

static void WriteWav( const std::string &path, const floatVec &L, const floatVec &R, int rate ) {
	FILE *f = fopen( path.c_str(), "wb" );
	if ( !f ) {
		fprintf( stderr, "could not write %s\n", path.c_str() );
		return;
	}
	const unsigned frames = (unsigned)L.size();
	const unsigned dataBytes = frames * 2 * 4;
	auto u32 = [f]( unsigned v ) { unsigned char b[4] = { (unsigned char)v, (unsigned char)( v >> 8 ), (unsigned char)( v >> 16 ), (unsigned char)( v >> 24 ) }; fwrite( b, 1, 4, f ); };
	auto u16 = [f]( unsigned v ) { unsigned char b[2] = { (unsigned char)v, (unsigned char)( v >> 8 ) }; fwrite( b, 1, 2, f ); };
	fwrite( "RIFF", 1, 4, f ); u32( 36 + dataBytes );
	fwrite( "WAVE", 1, 4, f );
	fwrite( "fmt ", 1, 4, f ); u32( 16 ); u16( 3 ); u16( 2 ); u32( rate ); u32( rate * 8 ); u16( 8 ); u16( 32 );
	fwrite( "data", 1, 4, f ); u32( dataBytes );
	for ( unsigned i = 0; i < frames; i++ ) {
		fwrite( &L[i], 4, 1, f );
		fwrite( &R[i], 4, 1, f );
	}
	fclose( f );
}

//===============================================================================
// parameter-change smoothness and cost
//===============================================================================

// Largest sample-to-sample second difference in [from, to): spikes in it are
// clicks; a smooth signal at these frequencies keeps it small.
static double MaxD2( const floatVec &x, size_t from, size_t to ) {
	double m = 0.0;
	for ( size_t i = from + 2; i < to && i < x.size(); i++ ) {
		const double d2 = fabs( (double)x[i] - 2.0 * x[i - 1] + x[i - 2] );
		if ( d2 > m ) {
			m = d2;
		}
	}
	return m;
}

static void SwitchTest( int rate, const std::string &outDir ) {
	printf( "\n=== parameter changes mid-stream (220 Hz tone, ours) ===\n" );
	const int frames = rate * 4;
	floatVec in( frames );
	for ( int i = 0; i < frames; i++ ) {
		in[i] = 0.5f * (float)sin( 2.0 * TEST_PI * 220.0 * i / rate );
	}

	// hardCut: Clear() first - the naive switch, as a reference for what a click
	// looks like to the detector
	struct change_t { bool hardCut; int at; idReverbParams p; };
	const idReverbParams hall = ToParams( presets[5].props );		// concert hall
	const idReverbParams cave = ToParams( presets[6].props );
	const idReverbParams room = ToParams( presets[2].props );
	idReverbParams louder = hall;
	louder.lateReverbGain = hall.lateReverbGain * 3.0f;
	louder.lateReverbPan[0] = 0.8f;

	struct scenario_t { const char *name; std::vector<change_t> changes; };
	std::vector<scenario_t> scenarios;
	scenarios.push_back( scenario_t{ "hall -> cave (structural)", { { false, rate, cave } } } );
	scenarios.push_back( scenario_t{ "hall late gain x3 + pan (ramped)", { { false, rate, louder } } } );
	scenarios.push_back( scenario_t{ "hall>cave>room>hall>cave in 150 ms", { { false, rate, cave }, { false, rate + rate / 20, room }, { false, rate + rate / 10, hall }, { false, rate + 3 * rate / 20, cave } } } );
	scenarios.push_back( scenario_t{ "reference: hall -> cave with Clear()", { { true, rate, cave } } } );

	// renders the tone through the reverb, applying the changes on the way
	auto render = [&]( const std::vector<change_t> &changes, floatVec &L, floatVec &R ) {
		idReverb rev;
		rev.Init( rate );
		rev.SetParams( hall );
		L.assign( frames, 0.0f );
		R.assign( frames, 0.0f );
		const int block = 512;
		size_t next = 0;
		for ( int pos = 0; pos < frames; pos += block ) {
			while ( next < changes.size() && changes[next].at <= pos ) {
				if ( changes[next].hardCut ) {
					rev.Clear();
				}
				rev.SetParams( changes[next].p );
				next++;
			}
			const int n = frames - pos < block ? frames - pos : block;
			rev.Process( &in[pos], &L[pos], &R[pos], n );
		}
	};
	auto maxD2 = [&]( const floatVec &L, const floatVec &R, int from, int to ) {
		const double l = MaxD2( L, from, to ), r = MaxD2( R, from, to );
		return l > r ? l : r;
	};

	printf( "  (max |d2| = largest second difference, a click detector; compared with the\n"
			"   steady state of the presets before and after the change)\n" );
	for ( size_t s = 0; s < scenarios.size(); s++ ) {
		const std::vector<change_t> &changes = scenarios[s].changes;
		floatVec L, R, tL, tR;
		render( changes, L, R );
		// the final preset alone, from the start, for its steady-state level
		std::vector<change_t> targetOnly;
		targetOnly.push_back( change_t{ false, 0, changes.back().p } );
		render( targetOnly, tL, tR );

		const int at = changes[0].at;
		const double before = maxD2( L, R, at - rate / 2, at );
		const double target = maxD2( tL, tR, at, frames );
		const double after = maxD2( L, R, at, at + rate );
		const double ref = before > target ? before : target;
		printf( "  %-40s before %.5f, target %.5f, during change %.5f (ratio %.2f)\n",
				scenarios[s].name, before, target, after, after / ( ref + 1e-12 ) );
		if ( !outDir.empty() ) {
			char file[64];
			snprintf( file, sizeof( file ), "/switch_%d.wav", (int)s );
			WriteWav( outDir + file, L, R, rate );
		}
	}
}

static void PerfTest( int rate ) {
	printf( "\n=== cost (ours) ===\n" );
	idReverb rev;
	rev.Init( rate );
	rev.SetParams( ToParams( presets[5].props ) );
	const int seconds = 30;
	const int block = 512;
	floatVec in( block ), L( block ), R( block );
	unsigned seed = 1;
	double timeSingle = 0.0, timeDouble = 0.0;
	for ( int pass = 0; pass < 2; pass++ ) {
		auto t0 = std::chrono::high_resolution_clock::now();
		const int blocks = seconds * rate / block;
		for ( int b = 0; b < blocks; b++ ) {
			if ( pass == 1 && b % ( rate / block ) == 0 ) {
				// keep two pipelines busy: alternate presets every second
				rev.SetParams( ToParams( presets[( b / ( rate / block ) ) % 2 ? 6 : 5].props ) );
			}
			for ( int i = 0; i < block; i++ ) {
				seed = seed * 1664525u + 1013904223u;
				in[i] = ( (int)( seed >> 9 ) - ( 1 << 22 ) ) * ( 1.0f / ( 1 << 22 ) );
			}
			rev.Process( in.data(), L.data(), R.data(), block );
		}
		auto t1 = std::chrono::high_resolution_clock::now();
		const double t = std::chrono::duration<double>( t1 - t0 ).count();
		( pass == 0 ? timeSingle : timeDouble ) = t;
	}
	const double blockMs = 1000.0 * block / rate;
	printf( "  one pipeline:    %.1f us per %d-frame block (%.2f ms of audio), %.0fx realtime\n",
			timeSingle / ( seconds * rate / block ) * 1e6, block, blockMs, seconds / timeSingle );
	printf( "  preset switches: %.1f us per block, %.0fx realtime\n",
			timeDouble / ( seconds * rate / block ) * 1e6, seconds / timeDouble );
}

//===============================================================================

int main( int argc, char **argv ) {
	int rate = 48000;
	std::string outDir;
	const char *only = NULL;
	for ( int i = 1; i < argc; i++ ) {
		if ( !strcmp( argv[i], "-o" ) && i + 1 < argc ) {
			outDir = argv[++i];
		} else if ( !strcmp( argv[i], "-r" ) && i + 1 < argc ) {
			rate = atoi( argv[++i] );
		} else if ( !strcmp( argv[i], "-p" ) && i + 1 < argc ) {
			only = argv[++i];
		} else {
			fprintf( stderr, "usage: %s [-o wavdir] [-r rate] [-p preset]\n", argv[0] );
			return 1;
		}
	}

	if ( !OpenALInit( rate ) ) {
		return 1;
	}
	printf( "sample rate %d Hz\n", rate );

	int worstBand = 0, worstLevel = 0;
	double worstBandPct = 0.0, worstLevelDb = 0.0;
	for ( size_t i = 0; i < sizeof( presets ) / sizeof( presets[0] ); i++ ) {
		if ( only && strcmp( only, presets[i].name ) ) {
			continue;
		}
		const idReverbParams p = ToParams( presets[i].props );
		float longest = p.decayTime;
		longest = p.decayTime * p.decayLFRatio > longest ? p.decayTime * p.decayLFRatio : longest;
		longest = p.decayTime * p.decayHFRatio > longest ? p.decayTime * p.decayHFRatio : longest;
		const int frames = (int)( ( 1.3f * longest + 0.5f ) * rate );

		floatVec aL, aR, oL, oR;
		if ( !RenderOpenAL( p, frames, aL, aR ) ) {
			return 1;
		}
		RenderOurs( p, rate, frames, oL, oR );
		const metrics_t a = Analyze( aL, aR, rate );
		const metrics_t o = Analyze( oL, oR, rate );
		PrintComparison( presets[i].name, a, o );

		const double band[4] = { Pct( a.rt60, o.rt60 ), Pct( a.rt60Low, o.rt60Low ), Pct( a.rt60Mid, o.rt60Mid ), Pct( a.rt60High, o.rt60High ) };
		for ( int b = 0; b < 4; b++ ) {
			if ( fabs( band[b] ) > fabs( worstBandPct ) ) {
				worstBandPct = band[b];
				worstBand = (int)i;
			}
		}
		if ( fabs( o.levelDb - a.levelDb ) > fabs( worstLevelDb ) ) {
			worstLevelDb = o.levelDb - a.levelDb;
			worstLevel = (int)i;
		}

		if ( !outDir.empty() ) {
			WriteWav( outDir + "/" + presets[i].name + "_openal.wav", aL, aR, rate );
			WriteWav( outDir + "/" + presets[i].name + "_ours.wav", oL, oR, rate );
		}
	}
	printf( "\nworst RT60 difference: %+.1f%% (%s), worst level difference: %+.2f dB (%s)\n",
			worstBandPct, presets[worstBand].name, worstLevelDb, presets[worstLevel].name );

	OpenALShutdown();

	if ( !only ) {
		SwitchTest( rate, outDir );
		PerfTest( rate );
	}
	return 0;
}
