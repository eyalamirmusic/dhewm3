/*
===========================================================================

dhewm3 - software EAX reverb

This file is part of dhewm3, a Doom 3 source port, and is distributed under
the terms of the GNU General Public License, version 3 or (at your option)
any later version. See COPYING.txt.

===========================================================================
*/

#ifndef __SND_REVERB_H__
#define __SND_REVERB_H__

#include <stddef.h>

/*
===============================================================================

	idReverb - an algorithmic reverb that behaves like OpenAL Soft's EAX reverb
	(AL_EFFECT_EAXREVERB), written for the software mixer that will replace
	OpenAL. It is a standalone DSP module: mono in, stereo out, no OpenAL.

	Structure (per "pipeline", see below), all with four parallel lines:

	  mono in -> room gain -> LF/HF shelves -> pre-delay line
	     early: four taps (reflections delay + a room-sized spread)
	            -> per-line all-pass (diffusion)
	            -> + reflected, delayed copy (secondary reflections)
	            -> early output
	     late:  scattered early signal -> late input delay (late delay)
	            -> 4-line feedback delay network with modulated delays,
	               per-line two-shelf T60 filters (LF / mid / HF decay)
	               and a vector all-pass for diffusion
	            -> late output
	  early and late lines are panned (reflections / late reverb pan) and
	  decoded to stereo the way OpenAL Soft's first-order stereo output does.

	Parameter changes that only touch output levels or panning are ramped.
	Anything that changes the structure (density, decay, filters, delays,
	modulation ...) starts a fresh pipeline: new input goes to the new one, the
	old one stops taking input and rings out naturally before it is retired.
	So a new preset can be set mid-stream without clicks, and a listener moving
	between areas gets the old area's tail fading under the new area's reverb.
	With all MAX_PIPELINES busy (several changes within a couple of seconds),
	the oldest tail is faded out over 20 ms and the change waits for it.

	The late feedback lines are read through a mild Gaussian low-pass kernel
	(needed anyway for the modulation), as OpenAL Soft's are; it accounts for
	a good part of the HF damping, so leaving it out would make tails brighter
	and longer at HF than OpenAL's.

	Threading: none of the methods lock. SetParams(), Clear() and Process()
	must be called from the same thread (or serialized by the caller, e.g.
	under the mixer's lock). Init() allocates and must not be called from the
	audio callback; nothing else allocates.

===============================================================================
*/

/*
================================================
idReverbParams

Maps 1:1 onto the AL_EAXREVERB_* properties that idEFXFile::ReadEffect sets
from a Doom 3 .efx "reverb <name> { ... }" block, in the same (EFX) units, so
the parser can fill it directly instead of calling alEffectf:

	.efx token                 field                 conversion in the parser
	"environment size"         density               clamp(size^3 / 16, 0, 1)
	"environment diffusion"    diffusion
	"room"                     gain                  mB -> gain
	"room hf"                  gainHF                mB -> gain
	"room lf"                  gainLF                mB -> gain
	"decay time"               decayTime             seconds
	"decay hf ratio"           decayHFRatio
	"decay lf ratio"           decayLFRatio
	"reflections"              reflectionsGain       mB -> gain
	"reflections delay"        reflectionsDelay      seconds
	"reflections pan"          reflectionsPan[3]
	"reverb"                   lateReverbGain        mB -> gain
	"reverb delay"             lateReverbDelay       seconds
	"reverb pan"               lateReverbPan[3]
	"echo time"                echoTime              seconds
	"echo depth"               echoDepth
	"modulation time"          modulationTime        seconds
	"modulation depth"         modulationDepth
	"air absorption hf"        airAbsorptionGainHF   mB -> gain
	"hf reference"             hfReference           Hz
	"lf reference"             lfReference           Hz
	"room rolloff factor"      roomRolloffFactor
	"flags" & 0x20             decayHFLimit

	(mB -> gain is pow(10, mB / 2000) clamped to the field's range.)

Fields the reverb core does not use, on purpose:
	echoTime, echoDepth   - OpenAL Soft accepts and ignores them too (its EAX
	                        reverb has had no echo stage for several releases),
	                        so matching it means leaving them out.
	roomRolloffFactor     - a per-source send attenuation, applied by the mixer
	                        on each voice's reverb send, not inside the reverb.
	airAbsorptionGainHF   - likewise per-source; the reverb only reads it for
	                        the decayHFLimit calculation, as OpenAL does.
================================================
*/
struct idReverbParams {
	float	density;				// 0 .. 1
	float	diffusion;				// 0 .. 1
	float	gain;					// 0 .. 1
	float	gainHF;					// 0 .. 1
	float	gainLF;					// 0 .. 1
	float	decayTime;				// 0.1 .. 20 s
	float	decayHFRatio;			// 0.1 .. 2
	float	decayLFRatio;			// 0.1 .. 2
	float	reflectionsGain;		// 0 .. 3.16
	float	reflectionsDelay;		// 0 .. 0.3 s
	float	reflectionsPan[3];		// EFX (left-handed) vector, length <= 1
	float	lateReverbGain;			// 0 .. 10
	float	lateReverbDelay;		// 0 .. 0.1 s
	float	lateReverbPan[3];		// EFX (left-handed) vector, length <= 1
	float	echoTime;				// 0.075 .. 0.25 s (unused, see above)
	float	echoDepth;				// 0 .. 1 (unused, see above)
	float	modulationTime;			// 0.04 .. 4 s
	float	modulationDepth;		// 0 .. 1
	float	airAbsorptionGainHF;	// 0.892 .. 1
	float	hfReference;			// 1000 .. 20000 Hz
	float	lfReference;			// 20 .. 1000 Hz
	float	roomRolloffFactor;		// 0 .. 10 (per-source, unused here)
	bool	decayHFLimit;

			idReverbParams() { SetDefaults(); }

	void	SetDefaults();			// the EFX defaults (== EFX_REVERB_PRESET_GENERIC)
	void	Clamp();				// clamp every field to its EFX range
};

class idReverb {
public:
					idReverb();
					~idReverb();

	// Allocates all delay memory for the given rate (sized for the maximum
	// parameter values) and sets the default parameters. Not real-time safe.
	bool			Init( int sampleRate );
	void			Shutdown();
	bool			IsInitialized() const { return buffer != 0; }
	int				GetSampleRate() const { return sampleRate; }

	// Real-time safe. Takes effect smoothly from the next Process() call.
	void			SetParams( const idReverbParams &params );
	const idReverbParams &GetParams() const { return params; }

	// Silences all internal state at once (e.g. on level load). Real-time safe.
	void			Clear();

	// Renders numFrames frames of reverb for the mono send monoIn and ADDS the
	// result to outL / outR (so several sources can be summed into one bus).
	// monoIn may alias neither output. Real-time safe.
	void			Process( const float *monoIn, float *outL, float *outR, int numFrames );

	static const int NUM_LINES = 4;
	static const int MAX_PIPELINES = 3;	// the live one plus up to two fading out

private:
	struct biquad_t {
		float	b0, b1, b2, a1, a2;
		float	z1, z2;
	};

	struct delayLine_t {
		float *		data;
		unsigned	mask;
	};

	struct ramp_t {
		float	cur;
		float	target;
		float	step;
	};

	enum pipelineState_t {
		PIPE_FREE,
		PIPE_ACTIVE,		// the one fed with input
		PIPE_FADING,		// input cut, tail ringing out
		PIPE_RETIRING		// output gains ramping to zero
	};

	struct pipeline_t {
		pipelineState_t	state;
		int				fadeSamples;		// how long a FADING pipeline rings before retiring

		// input stage
		ramp_t			inGain;
		biquad_t		inLF, inHF;
		delayLine_t		preDelay;			// mono: the input is omnidirectional
		int				earlyTap[NUM_LINES];
		int				lateTap[NUM_LINES];

		// early reflections
		delayLine_t		earlyAp[NUM_LINES];
		int				earlyApOffset[NUM_LINES];
		float			earlyApCoeff;
		delayLine_t		earlyDelay[NUM_LINES];
		int				earlyOffset[NUM_LINES];
		float			earlyCoeff;

		// late reverb
		delayLine_t		lateIn[NUM_LINES];
		float			densityGain;
		delayLine_t		lateLine[NUM_LINES];
		float			lateOffset[NUM_LINES];
		float			t60Mid[NUM_LINES];
		biquad_t		t60LF[NUM_LINES], t60HF[NUM_LINES];
		delayLine_t		vecAp[NUM_LINES];
		int				vecApOffset[NUM_LINES];
		float			vecApCoeff;
		float			mixX, mixY;			// scattering matrix coefficients

		// late line modulation
		float			modPhase;			// 0 .. 1
		float			modStep;
		float			modDepth;			// samples

		// output: per line, early / late, left / right
		ramp_t			earlyGain[NUM_LINES][2];
		ramp_t			lateGain[NUM_LINES][2];

		unsigned		pos;				// write position shared by all lines
		float *			memory;				// this pipeline's slice of the buffer
		size_t			memorySize;
	};

	int				sampleRate;
	float *			buffer;
	size_t			bufferSize;
	int				rampSamples;
	bool			fresh;					// nothing played since Init/Clear

	idReverbParams	params;					// what the live pipeline plays
	idReverbParams	pending;				// waiting for a free pipeline
	bool			hasPending;
	pipeline_t		pipes[MAX_PIPELINES];
	int				active;					// index into pipes, -1 if none

	size_t			LayoutPipeline( pipeline_t &p, float *mem );
	void			ClearPipeline( pipeline_t &p );
	void			StartRetire( pipeline_t &p );
	void			ConfigurePipeline( pipeline_t &p, const idReverbParams &rp, bool startSilent );
	void			SetOutputGains( pipeline_t &p, const idReverbParams &rp, bool immediate );
	void			SetInputGain( pipeline_t &p, float gain, bool immediate );
	static bool		NeedsNewPipeline( const idReverbParams &a, const idReverbParams &b );
	void			ProcessPipeline( pipeline_t &p, const float *in, float *outL, float *outR, int numFrames );

					idReverb( const idReverb & );
	void			operator=( const idReverb & );
};

#endif // !__SND_REVERB_H__
