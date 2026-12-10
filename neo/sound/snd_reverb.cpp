/*
===========================================================================

dhewm3 - software EAX reverb

This file is part of dhewm3, a Doom 3 source port, and is distributed under
the terms of the GNU General Public License, version 3 or (at your option)
any later version. See COPYING.txt.

===========================================================================
*/

#include <math.h>
#include <string.h>

#include "sound/snd_reverb.h"

/*
===============================================================================

	The structure and the parameter mapping follow OpenAL Soft's EAX reverb
	(alc/effects/reverb.cpp), which is the behaviour Doom 3's .efx files have
	been tuned against on every modern system, so presets keep sounding the
	way they do today. The code itself is our own; see snd_reverb.h for the
	overview.

	Units: times in seconds, gains linear, "norm" frequencies are f / rate.

===============================================================================
*/

static const float	REV_PI				= 3.14159265358979f;
static const float	SQRT2				= 1.41421356237f;
static const float	INV_SQRT2			= 0.70710678118f;
static const float	SQRT3				= 1.73205080757f;

static const float	SPEED_OF_SOUND		= 343.3f;		// m/s
static const float	DECAY_TARGET		= 0.001f;		// -60 dB, the T60 definition
static const float	MIN_DECAY_TIME		= 0.1f;
static const float	MAX_DECAY_TIME		= 20.0f;
static const float	MAX_REFL_DELAY		= 0.3f;
static const float	MAX_LATE_DELAY		= 0.1f;

// Room size: line lengths scale with cbrt(density * DENSITY_SCALE), clamped
// to >= 1. Density 1 (the EFX default, and what nearly every Doom 3 area gets
// since its "environment size" maps to size^3 / 16) is a 10x multiplier on the
// 5 m reference room below, i.e. a ~50 m average dimension.
static const float	DENSITY_SCALE		= 1000.0f;
static const float	MAX_DENSITY_MULT	= 10.0f;

// Delay-line modulation: the depth parameter swings the playback rate by up
// to +-5% (what OpenAL Soft settled on as closest to Creative hardware).
static const float	MOD_DEPTH_COEFF		= 0.05f;
static const float	MOD_REF_TIME		= 0.25f;		// default modulation time
static const float	MAX_MOD_DELAY		= MOD_DEPTH_COEFF / 4.0f * MOD_REF_TIME * 2.0f;

// Stereo decode of the first-order (2D) sound field, matching OpenAL Soft's
// plain stereo output (W, Y and X weights for the left speaker; the right one
// mirrors Y).
static const float	DECODE_W			= 0.5f;
static const float	DECODE_Y			= 0.288675135f;
static const float	DECODE_X			= 0.0552305643f;

// The mono send is treated as an omnidirectional (full-spread) source, which
// enters the first-order field at +3 dB - the same total energy a point source
// has - and is split equally onto the four A-format lines.
static const float	INPUT_SCALE			= 0.5f * SQRT2;

// Parameter ramps for levels/panning and for a pipeline's input crossfade.
static const float	RAMP_TIME			= 0.010f;
static const float	RETIRE_TIME			= 0.020f;
// OpenAL Soft lets an old pipeline ring for at most 100000 frames at 48 kHz.
static const float	MAX_FADE_TIME		= 100000.0f / 48000.0f;

// Flushes values that would otherwise decay into denormals in the feedback
// paths (costly on x86): adding and subtracting this rounds tiny values to 0.
static const float	DENORMAL_GUARD		= 1e-15f;

/*
================================================
The reference room

All the fixed line lengths come from a simple model of an average room with
dimension d = 5 m (scaled by the density multiplier at run time). With
r_a = d / c the average reflection delay and r_d = 2/3 r_a the spread between
the shortest and longest reflection:

  early taps        T_i = (2^(i/7) - 1) r_d             primary reflections
  early all-passes  A_i = 2^(i/7) r_d / 20
  early lines       E_i = 2 r_a (1 - 2/3 2^((3-i)/7))   primary -> opposite
  late lines        r_d, 2^(1/3) r_d, then 2 r_a minus those two
  late all-passes   L_i / 12
================================================
*/
static float EARLY_TAP_LEN[idReverb::NUM_LINES];
static float EARLY_AP_LEN[idReverb::NUM_LINES];
static float EARLY_LINE_LEN[idReverb::NUM_LINES];
static float LATE_LINE_LEN[idReverb::NUM_LINES];
static float LATE_AP_LEN[idReverb::NUM_LINES];

/*
================================================
Late-line read kernel

The late feedback lines are read through a 4-tap Gaussian kernel at a
fractional delay (needed for the modulation). It is deliberately not an
interpolator: even at a whole-sample delay it is a gentle low-pass
(0.18 / 0.64 / 0.18), applied once per trip around the loop. OpenAL Soft
reads its late lines through a similar Gaussian (SNES-style) filter, and that
loss is a large part of why its high frequencies die away faster than the
HF decay time alone says - so to sound the same, we do the same. The width
matches that filter's taps at a whole-sample delay.

Taps are at delays D-1, D, D+1, D+2 for a read at D + f.
================================================
*/
static const int	READ_PHASES = 256;
static const float	READ_KERNEL_K = 1.2608f;		// exp(-k d^2)
static float		READ_KERNEL[READ_PHASES + 1][4];

static void BuildReadKernel() {
	for ( int ph = 0; ph <= READ_PHASES; ph++ ) {
		const float f = (float)ph / READ_PHASES;
		float sum = 0.0f;
		for ( int t = 0; t < 4; t++ ) {
			const float d = (float)( t - 1 ) - f;
			READ_KERNEL[ph][t] = expf( -READ_KERNEL_K * d * d );
			sum += READ_KERNEL[ph][t];
		}
		for ( int t = 0; t < 4; t++ ) {
			READ_KERNEL[ph][t] /= sum;
		}
	}
}

static void BuildRoomModel() {
	const float roomDim = 5.0f;
	const float ra = roomDim / SPEED_OF_SOUND;
	const float rd = ra * 2.0f / 3.0f;

	for ( int i = 0; i < idReverb::NUM_LINES; i++ ) {
		const float p = powf( 2.0f, i / 7.0f );
		EARLY_TAP_LEN[i] = ( p - 1.0f ) * rd;
		EARLY_AP_LEN[i] = p * rd / 20.0f;
		EARLY_LINE_LEN[i] = 2.0f * ra * ( 1.0f - ( 2.0f / 3.0f ) * powf( 2.0f, ( 3 - i ) / 7.0f ) );
	}

	BuildReadKernel();

	LATE_LINE_LEN[0] = rd;
	LATE_LINE_LEN[1] = powf( 2.0f, 1.0f / 3.0f ) * rd;
	LATE_LINE_LEN[2] = 2.0f * ra - LATE_LINE_LEN[1];
	LATE_LINE_LEN[3] = 2.0f * ra - LATE_LINE_LEN[0];
	for ( int i = 0; i < idReverb::NUM_LINES; i++ ) {
		LATE_AP_LEN[i] = LATE_LINE_LEN[i] / 12.0f;
	}
}

/*
================================================
A-format to first-order B-format (W, Y, Z, X) for each line's output.

The early lines form a tetrahedron; the late lines are rotated so the first
two sit left/right in front and the last two up/down behind.
================================================
*/
static const float EARLY_A2B[idReverb::NUM_LINES][4] = {
	// W      Y      Z      X
	{ 0.5f,  0.5f,  0.5f,  0.5f },
	{ 0.5f, -0.5f, -0.5f,  0.5f },
	{ 0.5f,  0.5f, -0.5f, -0.5f },
	{ 0.5f, -0.5f,  0.5f, -0.5f },
};

static const float LATE_A2B[idReverb::NUM_LINES][4] = {
	// W      Y           Z           X
	{ 0.5f,  INV_SQRT2,  0.0f,       0.5f },
	{ 0.5f, -INV_SQRT2,  0.0f,       0.5f },
	{ 0.5f,  0.0f,      -INV_SQRT2, -0.5f },
	{ 0.5f,  0.0f,       INV_SQRT2, -0.5f },
};

//===============================================================================
// small helpers
//===============================================================================

static inline float ClampF( float v, float lo, float hi ) {
	return v < lo ? lo : ( v > hi ? hi : v );
}

static inline float MaxF( float a, float b ) { return a > b ? a : b; }
static inline float MinF( float a, float b ) { return a < b ? a : b; }

static size_t NextPow2( size_t n ) {
	size_t p = 1;
	while ( p < n ) {
		p <<= 1;
	}
	return p;
}

// Gain per pass through a loop of the given length so that the signal has
// dropped by 60 dB after decayTime.
static inline float DecayCoeff( float length, float decayTime ) {
	return powf( DECAY_TARGET, length / decayTime );
}

static inline float DensityMult( float density ) {
	return MaxF( 1.0f, cbrtf( density * DENSITY_SCALE ) );
}

/*
================================================
Shelving filters

RBJ cookbook shelves with a shelf slope of 1, where 'gain' is the gain at the
reference frequency (the shelf's midpoint), so the far side of the shelf ends
up at gain^2. That is how EFX's GainHF/GainLF and the T60 filters below are
meant: the gain/decay is exact at the HF/LF reference frequency.
================================================
*/
enum shelfType_t { SHELF_LOW, SHELF_HIGH };

static void SetShelf( float &b0, float &b1, float &b2, float &a1, float &a2,
					  shelfType_t type, float f0norm, float gain ) {
	gain = MaxF( gain, 0.001f );
	const float w0 = 2.0f * REV_PI * MinF( f0norm, 0.49f );
	const float cw = cosf( w0 );
	const float alpha = sinf( w0 ) * 0.5f * SQRT2;	// slope 1: 1/Q = sqrt(2)
	const float sa2 = 2.0f * sqrtf( gain ) * alpha;
	const float gp = gain + 1.0f;
	const float gm = gain - 1.0f;
	float nb0, nb1, nb2, na0, na1, na2;

	if ( type == SHELF_HIGH ) {
		nb0 =         gain * ( gp + gm * cw + sa2 );
		nb1 = -2.0f * gain * ( gm + gp * cw );
		nb2 =         gain * ( gp + gm * cw - sa2 );
		na0 =                  gp - gm * cw + sa2;
		na1 =  2.0f *        ( gm - gp * cw );
		na2 =                  gp - gm * cw - sa2;
	} else {
		nb0 =         gain * ( gp - gm * cw + sa2 );
		nb1 =  2.0f * gain * ( gm - gp * cw );
		nb2 =         gain * ( gp - gm * cw - sa2 );
		na0 =                  gp + gm * cw + sa2;
		na1 = -2.0f *        ( gm + gp * cw );
		na2 =                  gp + gm * cw - sa2;
	}

	const float inv = 1.0f / na0;
	b0 = nb0 * inv;
	b1 = nb1 * inv;
	b2 = nb2 * inv;
	a1 = na1 * inv;
	a2 = na2 * inv;
}

/*
================================================
Scattering matrix

A 4x4 rotation built from one parameter: x on the diagonal, +-y elsewhere,
with x^2 + 3y^2 = 1. Diffusion 0 is the identity (no mixing), diffusion 1 the
maximally mixing x = y = 1/2. Used both for the vector all-pass and the FDN
feedback.
================================================
*/
static inline void Scatter( float x, float y, const float in[4], float out[4] ) {
	out[0] = x * in[0] + y * (  in[1] - in[2] + in[3] );
	out[1] = x * in[1] + y * ( -in[0] + in[2] + in[3] );
	out[2] = x * in[2] + y * (  in[0] - in[1] + in[3] );
	out[3] = x * in[3] + y * ( -in[0] - in[1] - in[2] );
}

//===============================================================================
// idReverbParams
//===============================================================================

void idReverbParams::SetDefaults() {
	density = 1.0f;
	diffusion = 1.0f;
	gain = 0.32f;
	gainHF = 0.89f;
	gainLF = 1.0f;
	decayTime = 1.49f;
	decayHFRatio = 0.83f;
	decayLFRatio = 1.0f;
	reflectionsGain = 0.05f;
	reflectionsDelay = 0.007f;
	reflectionsPan[0] = reflectionsPan[1] = reflectionsPan[2] = 0.0f;
	lateReverbGain = 1.26f;
	lateReverbDelay = 0.011f;
	lateReverbPan[0] = lateReverbPan[1] = lateReverbPan[2] = 0.0f;
	echoTime = 0.25f;
	echoDepth = 0.0f;
	modulationTime = 0.25f;
	modulationDepth = 0.0f;
	airAbsorptionGainHF = 0.994f;
	hfReference = 5000.0f;
	lfReference = 250.0f;
	roomRolloffFactor = 0.0f;
	decayHFLimit = true;
}

void idReverbParams::Clamp() {
	density = ClampF( density, 0.0f, 1.0f );
	diffusion = ClampF( diffusion, 0.0f, 1.0f );
	gain = ClampF( gain, 0.0f, 1.0f );
	gainHF = ClampF( gainHF, 0.0f, 1.0f );
	gainLF = ClampF( gainLF, 0.0f, 1.0f );
	decayTime = ClampF( decayTime, 0.1f, 20.0f );
	decayHFRatio = ClampF( decayHFRatio, 0.1f, 2.0f );
	decayLFRatio = ClampF( decayLFRatio, 0.1f, 2.0f );
	reflectionsGain = ClampF( reflectionsGain, 0.0f, 3.16f );
	reflectionsDelay = ClampF( reflectionsDelay, 0.0f, MAX_REFL_DELAY );
	lateReverbGain = ClampF( lateReverbGain, 0.0f, 10.0f );
	lateReverbDelay = ClampF( lateReverbDelay, 0.0f, MAX_LATE_DELAY );
	echoTime = ClampF( echoTime, 0.075f, 0.25f );
	echoDepth = ClampF( echoDepth, 0.0f, 1.0f );
	modulationTime = ClampF( modulationTime, 0.04f, 4.0f );
	modulationDepth = ClampF( modulationDepth, 0.0f, 1.0f );
	airAbsorptionGainHF = ClampF( airAbsorptionGainHF, 0.892f, 1.0f );
	hfReference = ClampF( hfReference, 1000.0f, 20000.0f );
	lfReference = ClampF( lfReference, 20.0f, 1000.0f );
	roomRolloffFactor = ClampF( roomRolloffFactor, 0.0f, 10.0f );
	// EFX rejects pan vectors longer than 1; scale them back instead
	float *pans[2] = { reflectionsPan, lateReverbPan };
	for ( int i = 0; i < 2; i++ ) {
		float *v = pans[i];
		const float len = sqrtf( v[0] * v[0] + v[1] * v[1] + v[2] * v[2] );
		if ( len > 1.0f ) {
			v[0] /= len;
			v[1] /= len;
			v[2] /= len;
		}
	}
}

//===============================================================================
// idReverb
//===============================================================================

idReverb::idReverb() {
	sampleRate = 0;
	buffer = 0;
	bufferSize = 0;
	rampSamples = 1;
	fresh = true;
	hasPending = false;
	active = -1;
	memset( pipes, 0, sizeof( pipes ) );
}

idReverb::~idReverb() {
	Shutdown();
}

void idReverb::Shutdown() {
	delete[] buffer;
	buffer = 0;
	bufferSize = 0;
	sampleRate = 0;
	hasPending = false;
	active = -1;
	memset( pipes, 0, sizeof( pipes ) );
}

/*
================
idReverb::LayoutPipeline

Hands out the delay lines of one pipeline from mem (or only measures them if
mem is NULL). Every line is sized for the largest room and the longest
delays, so nothing has to be reallocated when parameters change.
================
*/
size_t idReverb::LayoutPipeline( pipeline_t &p, float *mem ) {
	const float rate = (float)sampleRate;
	size_t used = 0;

	struct local {
		static void Take( delayLine_t &line, float seconds, int extra, float rate, float *mem, size_t &used ) {
			const size_t len = NextPow2( (size_t)ceilf( seconds * rate ) + extra + 1 );
			line.data = mem ? mem + used : 0;
			line.mask = (unsigned)( len - 1 );
			used += len;
		}
	};

	local::Take( p.preDelay, MAX_REFL_DELAY + EARLY_TAP_LEN[NUM_LINES - 1] * MAX_DENSITY_MULT, 0, rate, mem, used );
	for ( int i = 0; i < NUM_LINES; i++ ) {
		local::Take( p.earlyAp[i], EARLY_AP_LEN[i] * MAX_DENSITY_MULT, 0, rate, mem, used );
		local::Take( p.earlyDelay[i], EARLY_LINE_LEN[i] * MAX_DENSITY_MULT, 0, rate, mem, used );
		local::Take( p.lateIn[i], MAX_LATE_DELAY + ( LATE_LINE_LEN[NUM_LINES - 1] - LATE_LINE_LEN[0] ) / NUM_LINES * MAX_DENSITY_MULT, 0, rate, mem, used );
		local::Take( p.vecAp[i], LATE_AP_LEN[i] * MAX_DENSITY_MULT, 0, rate, mem, used );
		local::Take( p.lateLine[i], LATE_LINE_LEN[i] * MAX_DENSITY_MULT + MAX_MOD_DELAY, 4, rate, mem, used );
	}

	p.memory = mem;
	p.memorySize = used;
	return used;
}

bool idReverb::Init( int rate ) {
	Shutdown();
	if ( rate < 8000 ) {
		return false;
	}

	BuildRoomModel();
	sampleRate = rate;
	rampSamples = (int)( RAMP_TIME * rate );
	if ( rampSamples < 1 ) {
		rampSamples = 1;
	}

	const size_t perPipe = LayoutPipeline( pipes[0], 0 );
	bufferSize = perPipe * MAX_PIPELINES;
	buffer = new float[bufferSize];
	memset( buffer, 0, bufferSize * sizeof( float ) );
	for ( int i = 0; i < MAX_PIPELINES; i++ ) {
		LayoutPipeline( pipes[i], buffer + perPipe * i );
		ClearPipeline( pipes[i] );
		pipes[i].state = PIPE_FREE;
	}

	fresh = true;
	active = -1;
	idReverbParams defaults;
	SetParams( defaults );
	return true;
}

/*
================
idReverb::ClearPipeline

Silences the pipeline's delay lines and filter states; leaves the
configuration alone.
================
*/
void idReverb::ClearPipeline( pipeline_t &p ) {
	if ( p.memory ) {
		memset( p.memory, 0, p.memorySize * sizeof( float ) );
	}
	p.inLF.z1 = p.inLF.z2 = 0.0f;
	p.inHF.z1 = p.inHF.z2 = 0.0f;
	for ( int i = 0; i < NUM_LINES; i++ ) {
		p.t60LF[i].z1 = p.t60LF[i].z2 = 0.0f;
		p.t60HF[i].z1 = p.t60HF[i].z2 = 0.0f;
	}
	p.modPhase = 0.0f;
	p.pos = 0;
}

void idReverb::Clear() {
	if ( !buffer ) {
		return;
	}
	for ( int i = 0; i < MAX_PIPELINES; i++ ) {
		ClearPipeline( pipes[i] );
		if ( i != active ) {
			pipes[i].state = PIPE_FREE;
		}
	}
	if ( hasPending ) {
		params = pending;
		hasPending = false;
	}
	if ( active >= 0 ) {
		// start over at the target levels, without ramps
		ConfigurePipeline( pipes[active], params, false );
		SetInputGain( pipes[active], params.gain, true );
		SetOutputGains( pipes[active], params, true );
	}
	fresh = true;
}

/*
================
idReverb::SetInputGain
================
*/
void idReverb::SetInputGain( pipeline_t &p, float gain, bool immediate ) {
	p.inGain.target = gain;
	if ( immediate ) {
		p.inGain.cur = gain;
		p.inGain.step = 0.0f;
	} else {
		p.inGain.step = ( gain - p.inGain.cur ) / rampSamples;
	}
}

/*
================
idReverb::SetOutputGains

Pans each line's output with the reflections / late reverb pan vector and
folds the stereo decode into one gain per line and channel.

A pan vector v (EFX coordinates, |v| <= 1) focuses the field towards v: it
keeps the omni part, scales the directional part of each line by 1 - |v| and
adds sqrt(3) v (the first-order N3D encoding of the direction) on W's behalf.
================
*/
void idReverb::SetOutputGains( pipeline_t &p, const idReverbParams &rp, bool immediate ) {
	for ( int pass = 0; pass < 2; pass++ ) {
		const float *pan = pass == 0 ? rp.reflectionsPan : rp.lateReverbPan;
		const float (*a2b)[4] = pass == 0 ? EARLY_A2B : LATE_A2B;
		const float level = pass == 0 ? rp.reflectionsGain : rp.lateReverbGain;
		ramp_t (*gains)[2] = pass == 0 ? p.earlyGain : p.lateGain;

		// EFX pan is left-handed: +x right, +y up, +z front. In B-format terms
		// that is Y = -x, Z = y, X = z.
		float dir[3] = { -pan[0], pan[1], pan[2] };
		float mag = sqrtf( pan[0] * pan[0] + pan[1] * pan[1] + pan[2] * pan[2] );
		float scale = SQRT3;
		if ( mag > 1.0f ) {
			scale = SQRT3 / mag;
			mag = 1.0f;
		}
		for ( int k = 0; k < 3; k++ ) {
			dir[k] *= scale;
		}

		for ( int i = 0; i < NUM_LINES; i++ ) {
			const float w = a2b[i][0];
			const float y = a2b[i][0] * dir[0] + ( 1.0f - mag ) * a2b[i][1];
			const float x = a2b[i][0] * dir[2] + ( 1.0f - mag ) * a2b[i][3];
			// (Z is not reproduced by stereo output)
			const float l = ( DECODE_W * w + DECODE_Y * y + DECODE_X * x ) * level;
			const float r = ( DECODE_W * w - DECODE_Y * y + DECODE_X * x ) * level;
			const float target[2] = { l, r };
			for ( int c = 0; c < 2; c++ ) {
				ramp_t &g = gains[i][c];
				g.target = target[c];
				if ( immediate ) {
					g.cur = g.target;
					g.step = 0.0f;
				} else {
					g.step = ( g.target - g.cur ) / rampSamples;
				}
			}
		}
	}
}

/*
================
idReverb::NeedsNewPipeline

Anything other than the output levels, the room gain and the panning changes
delay lengths or filters, which would click if switched in place.
================
*/
bool idReverb::NeedsNewPipeline( const idReverbParams &a, const idReverbParams &b ) {
	return a.density != b.density
		|| a.diffusion != b.diffusion
		|| a.gainHF != b.gainHF
		|| a.gainLF != b.gainLF
		|| a.decayTime != b.decayTime
		|| a.decayHFRatio != b.decayHFRatio
		|| a.decayLFRatio != b.decayLFRatio
		|| a.reflectionsDelay != b.reflectionsDelay
		|| a.lateReverbDelay != b.lateReverbDelay
		|| a.modulationTime != b.modulationTime
		|| a.modulationDepth != b.modulationDepth
		|| a.airAbsorptionGainHF != b.airAbsorptionGainHF
		|| a.hfReference != b.hfReference
		|| a.lfReference != b.lfReference
		|| a.decayHFLimit != b.decayHFLimit;
}

/*
================
idReverb::ConfigurePipeline

Derives all delay offsets and coefficients of a pipeline from the EFX
parameters. Gains are set separately (SetInputGain / SetOutputGains).
================
*/
void idReverb::ConfigurePipeline( pipeline_t &p, const idReverbParams &rp, bool startSilent ) {
	const float rate = (float)sampleRate;
	const float densityMult = DensityMult( rp.density );
	const float diffusion = rp.diffusion;

	// DecayHFLimit: don't let the HF decay outlast what air absorption over
	// the distance sound travels in decayTime would allow.
	float hfRatio = rp.decayHFRatio;
	if ( rp.decayHFLimit && rp.airAbsorptionGainHF < 1.0f ) {
		// decay length (in seconds of travel) at which air absorption alone
		// reaches -60 dB, turned into a ratio of decayTime
		const float absorbLength = log10f( rp.airAbsorptionGainHF ) * rp.decayTime / -3.0f;
		const float limitRatio = 1.0f / ( SPEED_OF_SOUND * absorbLength );
		hfRatio = MinF( hfRatio, limitRatio );
	}

	const float midDecay = rp.decayTime;
	const float lfDecay = ClampF( rp.decayTime * rp.decayLFRatio, MIN_DECAY_TIME, MAX_DECAY_TIME );
	const float hfDecay = ClampF( rp.decayTime * hfRatio, MIN_DECAY_TIME, MAX_DECAY_TIME );
	const float hfNorm = MinF( rp.hfReference / rate, 0.49f );
	const float lfNorm = MinF( rp.lfReference / rate, 0.49f );

	// input shelves (room HF / LF)
	SetShelf( p.inHF.b0, p.inHF.b1, p.inHF.b2, p.inHF.a1, p.inHF.a2, SHELF_HIGH, hfNorm, rp.gainHF );
	SetShelf( p.inLF.b0, p.inLF.b1, p.inLF.b2, p.inLF.a1, p.inLF.a2, SHELF_LOW, lfNorm, rp.gainLF );

	// early taps spread with the room, after the reflections delay; the late
	// taps continue on from the early lines into the late network, after the
	// late reverb delay (which EAX defines relative to the reflections)
	for ( int i = 0; i < NUM_LINES; i++ ) {
		p.earlyTap[i] = (int)( ( EARLY_TAP_LEN[i] * densityMult + rp.reflectionsDelay ) * rate );
		const float lateSpread = ( LATE_LINE_LEN[i] - LATE_LINE_LEN[0] ) / NUM_LINES;
		p.lateTap[i] = (int)( ( lateSpread * densityMult + rp.lateReverbDelay ) * rate );
	}

	// early reflections
	p.earlyApCoeff = diffusion * diffusion * INV_SQRT2;
	float earlyAvg = 0.0f;
	for ( int i = 0; i < NUM_LINES; i++ ) {
		p.earlyApOffset[i] = (int)( EARLY_AP_LEN[i] * densityMult * rate );
		p.earlyOffset[i] = (int)( EARLY_LINE_LEN[i] * densityMult * rate );
		earlyAvg += EARLY_LINE_LEN[i];
	}
	earlyAvg = earlyAvg / NUM_LINES * densityMult;
	p.earlyCoeff = DecayCoeff( earlyAvg, rp.decayTime );

	// scattering
	const float t = diffusion * atanf( SQRT3 );
	p.mixX = cosf( t );
	p.mixY = sinf( t ) / SQRT3;

	// modulation: the rate follows the time; the depth is scaled with the time
	// up to the default time so a given depth means a similar pitch swing
	p.modStep = 1.0f / ( rate * rp.modulationTime );
	const float modTime = MinF( rp.modulationTime, MOD_REF_TIME );
	p.modDepth = MOD_DEPTH_COEFF / 4.0f * modTime * rp.modulationDepth * rate;
	if ( startSilent ) {
		p.modPhase = 0.0f;
	}

	// late reverb
	float lateAvg = 0.0f, apAvg = 0.0f;
	for ( int i = 0; i < NUM_LINES; i++ ) {
		lateAvg += LATE_LINE_LEN[i];
		apAvg += LATE_AP_LEN[i];
	}
	lateAvg /= NUM_LINES;
	apAvg /= NUM_LINES;

	// Input attenuation that keeps the late level independent of room size
	// and decay time: a loop with gain a has sum(a^2n) = 1 / (1 - a^2) energy,
	// so scale the input by sqrt(1 - a^2), with a for the average loop length
	// and a decay time averaged over the bands by (linear) bandwidth.
	const float bandScale = rate / 20000.0f;
	const float weightedDecay = lfNorm * bandScale * lfDecay
							  + ( hfNorm - lfNorm ) * bandScale * midDecay
							  + ( 1.0f - hfNorm * bandScale ) * hfDecay;
	const float a = DecayCoeff( ( lateAvg + apAvg ) * densityMult, weightedDecay );
	p.densityGain = sqrtf( 1.0f - a * a );

	p.vecApCoeff = diffusion * diffusion * INV_SQRT2;
	for ( int i = 0; i < NUM_LINES; i++ ) {
		p.vecApOffset[i] = (int)( LATE_AP_LEN[i] * densityMult * rate );
		const float lineLen = LATE_LINE_LEN[i] * densityMult;
		float offset = floorf( lineLen * rate + 0.5f );
		if ( offset < 3.0f ) {
			offset = 3.0f;
		}
		p.lateOffset[i] = offset;

		// T60 filters, per line: the loop length includes the all-pass (whose
		// effective delay shifts towards the average as diffusion rises) and
		// the average modulation delay
		const float apLen = ( LATE_AP_LEN[i] + ( apAvg - LATE_AP_LEN[i] ) * diffusion ) * densityMult;
		const float loopLen = lineLen + apLen + p.modDepth / rate;
		const float mid = DecayCoeff( loopLen, midDecay );
		const float lf = DecayCoeff( loopLen, lfDecay ) / mid;
		const float hf = DecayCoeff( loopLen, hfDecay ) / mid;
		p.t60Mid[i] = mid;
		SetShelf( p.t60LF[i].b0, p.t60LF[i].b1, p.t60LF[i].b2, p.t60LF[i].a1, p.t60LF[i].a2, SHELF_LOW, lfNorm, lf );
		SetShelf( p.t60HF[i].b0, p.t60HF[i].b1, p.t60HF[i].b2, p.t60HF[i].a1, p.t60HF[i].a2, SHELF_HIGH, hfNorm, hf );
	}

	// How long this pipeline keeps ringing once it stops taking input: until
	// the late reverb has decayed to -60 dB of the input level, capped.
	const float decayBase = rp.gain * rp.lateReverbGain;
	float ringTime = rp.reflectionsDelay + rp.lateReverbDelay;
	if ( decayBase > DECAY_TARGET ) {
		ringTime += log10f( DECAY_TARGET / decayBase ) / -3.0f * rp.decayTime;
	}
	p.fadeSamples = (int)( MinF( ringTime, MAX_FADE_TIME ) * rate );
}

/*
================
idReverb::SetParams
================
*/
void idReverb::SetParams( const idReverbParams &newParams ) {
	if ( !buffer ) {
		return;
	}

	idReverbParams rp = newParams;
	rp.Clamp();
	hasPending = false;		// superseded, whatever it was

	if ( active < 0 || fresh ) {
		// nothing is playing: configure in place, no ramps
		if ( active < 0 ) {
			active = 0;
		}
		for ( int i = 0; i < MAX_PIPELINES; i++ ) {
			if ( i != active ) {
				pipes[i].state = PIPE_FREE;
			}
		}
		pipeline_t &p = pipes[active];
		ClearPipeline( p );
		ConfigurePipeline( p, rp, true );
		SetInputGain( p, rp.gain, true );
		SetOutputGains( p, rp, true );
		p.state = PIPE_ACTIVE;
		params = rp;
		return;
	}

	if ( !NeedsNewPipeline( params, rp ) ) {
		// levels and panning only: ramp them on the live pipeline
		pipeline_t &p = pipes[active];
		ConfigurePipeline( p, rp, false );	// same structure; refreshes the ring time
		SetInputGain( p, rp.gain, false );
		SetOutputGains( p, rp, false );
		params = rp;
		return;
	}

	// Structural change: the live pipeline stops taking input and rings out;
	// a fresh one takes over.
	int next = -1;
	for ( int i = 0; i < MAX_PIPELINES; i++ ) {
		if ( i != active && pipes[i].state == PIPE_FREE ) {
			next = i;
			break;
		}
	}

	if ( next < 0 ) {
		// All busy (several changes within a couple of seconds). Rather than
		// reconfigure a pipeline that is still ringing, which would click,
		// cut the oldest tail short with a quick fade and switch once it is
		// free, RETIRE_TIME (plus at most one Process block) later. The live
		// pipeline keeps playing the current preset meanwhile; a newer
		// SetParams just replaces the pending one.
		bool retiring = false;
		int victim = -1;
		for ( int i = 0; i < MAX_PIPELINES; i++ ) {
			if ( i == active ) {
				continue;
			}
			if ( pipes[i].state == PIPE_RETIRING ) {
				retiring = true;
			} else if ( victim < 0 || pipes[i].fadeSamples < pipes[victim].fadeSamples ) {
				victim = i;
			}
		}
		if ( !retiring && victim >= 0 ) {
			StartRetire( pipes[victim] );
		}
		pending = rp;
		hasPending = true;
		return;
	}

	pipeline_t &old = pipes[active];
	SetInputGain( old, 0.0f, false );
	old.state = PIPE_FADING;

	// the new pipeline's input fades in while the old one's fades out; its
	// output starts at full level (it is silent until input arrives)
	pipeline_t &p = pipes[next];
	ClearPipeline( p );
	p.inGain.cur = 0.0f;
	ConfigurePipeline( p, rp, true );
	SetInputGain( p, rp.gain, false );
	SetOutputGains( p, rp, true );
	p.state = PIPE_ACTIVE;
	active = next;
	params = rp;
}

/*
================
idReverb::StartRetire

Ramps a pipeline's output to silence over RETIRE_TIME; it is free after that.
================
*/
void idReverb::StartRetire( pipeline_t &p ) {
	const int n = (int)( RETIRE_TIME * sampleRate ) + 1;
	for ( int l = 0; l < NUM_LINES; l++ ) {
		for ( int c = 0; c < 2; c++ ) {
			p.earlyGain[l][c].target = 0.0f;
			p.earlyGain[l][c].step = -p.earlyGain[l][c].cur / n;
			p.lateGain[l][c].target = 0.0f;
			p.lateGain[l][c].step = -p.lateGain[l][c].cur / n;
		}
	}
	SetInputGain( p, 0.0f, false );
	p.fadeSamples = n;
	p.state = PIPE_RETIRING;
}

/*
================
idReverb::Process
================
*/
void idReverb::Process( const float *monoIn, float *outL, float *outR, int numFrames ) {
	if ( !buffer || numFrames <= 0 ) {
		return;
	}
	fresh = false;

	for ( int i = 0; i < MAX_PIPELINES; i++ ) {
		pipeline_t &p = pipes[i];
		if ( p.state == PIPE_FREE ) {
			continue;
		}

		ProcessPipeline( p, monoIn, outL, outR, numFrames );

		if ( p.state == PIPE_FADING ) {
			p.fadeSamples -= numFrames;
			if ( p.fadeSamples <= 0 ) {
				StartRetire( p );
			}
		} else if ( p.state == PIPE_RETIRING ) {
			p.fadeSamples -= numFrames;
			if ( p.fadeSamples <= 0 ) {
				p.state = PIPE_FREE;
			}
		}
	}

	// a structural change that had to wait for a free pipeline
	if ( hasPending ) {
		for ( int i = 0; i < MAX_PIPELINES; i++ ) {
			if ( pipes[i].state == PIPE_FREE ) {
				hasPending = false;
				SetParams( pending );
				break;
			}
		}
	}
}

static inline float RampStep( float cur, float step, float target ) {
	const float next = cur + step;
	// stop exactly on the target, from either side
	if ( step == 0.0f || ( step > 0.0f && next >= target ) || ( step < 0.0f && next <= target ) ) {
		return target;
	}
	return next;
}

static inline float Biquad( float x, float b0, float b1, float b2, float a1, float a2, float &z1, float &z2 ) {
	// transposed direct form II
	const float y = x * b0 + z1;
	z1 = x * b1 - y * a1 + z2;
	z2 = x * b2 - y * a2;
	return y;
}

/*
================
idReverb::ProcessPipeline

One sample at a time across the four lines. Every delay is at least one
sample except the taps, which read after the write.
================
*/
void idReverb::ProcessPipeline( pipeline_t &p, const float *in, float *outL, float *outR, int numFrames ) {
	unsigned pos = p.pos;

	// gains that are not ramping can skip the per-sample update
	bool outRamping = false;
	for ( int l = 0; l < NUM_LINES; l++ ) {
		for ( int c = 0; c < 2; c++ ) {
			if ( p.earlyGain[l][c].cur != p.earlyGain[l][c].target || p.lateGain[l][c].cur != p.lateGain[l][c].target ) {
				outRamping = true;
			}
		}
	}
	const bool modulated = p.modDepth > 0.0f;

	for ( int n = 0; n < numFrames; n++ ) {
		// --- input: room gain, LF/HF shelves, into the pre-delay
		if ( p.inGain.cur != p.inGain.target ) {
			p.inGain.cur = RampStep( p.inGain.cur, p.inGain.step, p.inGain.target );
		}
		float s = in[n] * INPUT_SCALE * p.inGain.cur;
		s = Biquad( s, p.inHF.b0, p.inHF.b1, p.inHF.b2, p.inHF.a1, p.inHF.a2, p.inHF.z1, p.inHF.z2 );
		s = Biquad( s, p.inLF.b0, p.inLF.b1, p.inLF.b2, p.inLF.a1, p.inLF.a2, p.inLF.z1, p.inLF.z2 );
		s += DENORMAL_GUARD;
		s -= DENORMAL_GUARD;
		p.preDelay.data[pos & p.preDelay.mask] = s;

		// --- early reflections
		float ap[NUM_LINES];
		float early[NUM_LINES];
		for ( int i = 0; i < NUM_LINES; i++ ) {
			const float x = p.preDelay.data[( pos - p.earlyTap[i] ) & p.preDelay.mask];
			// per-line all-pass for some diffusion of the primary reflections
			delayLine_t &d = p.earlyAp[i];
			const float y = d.data[( pos - p.earlyApOffset[i] ) & d.mask] - p.earlyApCoeff * x;
			float w = x + p.earlyApCoeff * y;
			w += DENORMAL_GUARD;
			w -= DENORMAL_GUARD;
			d.data[pos & d.mask] = w;
			ap[i] = y;
		}
		// secondary reflections: the primaries reflected through the room
		// centre (each line feeds the others, negated), delayed and attenuated
		const float apHalfSum = 0.5f * ( ap[0] + ap[1] + ap[2] + ap[3] );
		for ( int i = 0; i < NUM_LINES; i++ ) {
			delayLine_t &d = p.earlyDelay[i];
			early[i] = ap[i] + p.earlyCoeff * d.data[( pos - p.earlyOffset[i] ) & d.mask];
			d.data[pos & d.mask] = ap[i] - apHalfSum;
		}

		// the scattered primaries feed the late reverb's input line
		float scat[NUM_LINES];
		Scatter( p.mixX, p.mixY, ap, scat );
		for ( int i = 0; i < NUM_LINES; i++ ) {
			p.lateIn[i].data[pos & p.lateIn[i].mask] = scat[i];
		}

		// --- late reverb
		float modDelay = 0.0f;
		if ( modulated ) {
			modDelay = ( sinf( 2.0f * REV_PI * p.modPhase ) + 1.0f ) * p.modDepth;
			p.modPhase += p.modStep;
			if ( p.modPhase >= 1.0f ) {
				p.modPhase -= 1.0f;
			}
		}

		float late[NUM_LINES];
		for ( int i = 0; i < NUM_LINES; i++ ) {
			const delayLine_t &d = p.lateLine[i];
			// read through the Gaussian kernel at the (modulated) delay
			const float delay = p.lateOffset[i] + modDelay;
			const int whole = (int)delay;
			int phase = (int)( ( delay - (float)whole ) * READ_PHASES + 0.5f );
			const float *k = READ_KERNEL[phase];
			const unsigned base = pos - (unsigned)whole;
			float fb = d.data[( base + 1 ) & d.mask] * k[0]
					 + d.data[base & d.mask] * k[1]
					 + d.data[( base - 1 ) & d.mask] * k[2]
					 + d.data[( base - 2 ) & d.mask] * k[3];
			// frequency-dependent decay for this loop
			fb *= p.t60Mid[i];
			biquad_t &lf = p.t60LF[i];
			biquad_t &hf = p.t60HF[i];
			fb = Biquad( fb, hf.b0, hf.b1, hf.b2, hf.a1, hf.a2, hf.z1, hf.z2 );
			fb = Biquad( fb, lf.b0, lf.b1, lf.b2, lf.a1, lf.a2, lf.z1, lf.z2 );

			const delayLine_t &li = p.lateIn[i];
			late[i] = fb + li.data[( pos - p.lateTap[i] ) & li.mask] * p.densityGain;
		}

		// vector all-pass: four all-passes whose delay elements are mixed by
		// the scattering matrix
		float vapIn[NUM_LINES];
		for ( int i = 0; i < NUM_LINES; i++ ) {
			delayLine_t &d = p.vecAp[i];
			const float x = late[i];
			const float y = d.data[( pos - p.vecApOffset[i] ) & d.mask] - p.vecApCoeff * x;
			vapIn[i] = x + p.vecApCoeff * y;
			late[i] = y;
		}
		float vapMixed[NUM_LINES];
		Scatter( p.mixX, p.mixY, vapIn, vapMixed );
		for ( int i = 0; i < NUM_LINES; i++ ) {
			float w = vapMixed[i];
			w += DENORMAL_GUARD;
			w -= DENORMAL_GUARD;
			p.vecAp[i].data[pos & p.vecAp[i].mask] = w;
		}

		// feedback: reverse the lines (each feeds its spatial opposite),
		// scatter, and write back into the delay lines
		const float rev[NUM_LINES] = { late[3], late[2], late[1], late[0] };
		float fbMixed[NUM_LINES];
		Scatter( p.mixX, p.mixY, rev, fbMixed );
		for ( int i = 0; i < NUM_LINES; i++ ) {
			float w = fbMixed[i];
			w += DENORMAL_GUARD;
			w -= DENORMAL_GUARD;
			p.lateLine[i].data[pos & p.lateLine[i].mask] = w;
		}

		// --- output
		if ( outRamping ) {
			for ( int l = 0; l < NUM_LINES; l++ ) {
				for ( int c = 0; c < 2; c++ ) {
					ramp_t &e = p.earlyGain[l][c];
					ramp_t &g = p.lateGain[l][c];
					e.cur = RampStep( e.cur, e.step, e.target );
					g.cur = RampStep( g.cur, g.step, g.target );
				}
			}
		}
		float l = 0.0f, r = 0.0f;
		for ( int i = 0; i < NUM_LINES; i++ ) {
			l += early[i] * p.earlyGain[i][0].cur + late[i] * p.lateGain[i][0].cur;
			r += early[i] * p.earlyGain[i][1].cur + late[i] * p.lateGain[i][1].cur;
		}
		outL[n] += l;
		outR[n] += r;

		pos++;
	}

	p.pos = pos;
}
