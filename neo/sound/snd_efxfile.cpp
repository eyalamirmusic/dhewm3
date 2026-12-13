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

#include "sys/platform.h"
#include "idlib/math/Math.h"

#include "sound/snd_local.h"

/*
===============
idEFXFile::idEFXFile
===============
*/
idEFXFile::idEFXFile( void ) {
}

/*
===============
idEFXFile::Clear
===============
*/
void idEFXFile::Clear( void ) {
	effects.DeleteContents( true );
}

/*
===============
idEFXFile::~idEFXFile
===============
*/
idEFXFile::~idEFXFile( void ) {
	Clear();
}

/*
===============
idEFXFile::FindEffect
===============
*/
bool idEFXFile::FindEffect( idStr &name, const idSoundEffect **effect ) {
	for ( int i = 0; i < effects.Num(); i++ ) {
		if ( effects[i]->name == name ) {
			*effect = effects[i];
			return true;
		}
	}
	return false;
}

/*
===============
idEFXFile::ReadEffect

The .efx syntax and conversions OpenAL's EFX used, into idReverbParams. As
alEffectf did, a value outside the property's EFX range is rejected (with a
warning) and the property keeps its previous value; gains converted from
millibels are clamped first.
===============
*/
static void SetReverbParam( idReverbParams &p, float idReverbParams::*field, float value, const char *what, bool clamp ) {
	float old = p.*field;
	p.*field = value;

	idReverbParams clamped = p;
	clamped.Clamp();
	if ( clamped.*field == value ) {
		return;
	}
	if ( clamp ) {
		p.*field = clamped.*field;
	} else {
		p.*field = old;
		common->Warning( "idEFXFile: reverb '%s' %.3f is out of range, ignored", what, value );
	}
}

static void SetReverbPan( idReverbParams &p, float pan[3], float x, float y, float z, const char *what ) {
	float old[3] = { pan[0], pan[1], pan[2] };
	pan[0] = x; pan[1] = y; pan[2] = z;

	idReverbParams clamped = p;
	clamped.Clamp();
	const float *c = ( pan == p.reflectionsPan ) ? clamped.reflectionsPan : clamped.lateReverbPan;
	if ( c[0] != x || c[1] != y || c[2] != z ) {
		pan[0] = old[0]; pan[1] = old[1]; pan[2] = old[2];
		common->Warning( "idEFXFile: reverb '%s' (%.3f %.3f %.3f) is out of range, ignored", what, x, y, z );
	}
}

static inline float mB_to_gain( float millibels ) {
	return idMath::Pow( 10.0f, millibels / 2000.0f );
}

bool idEFXFile::ReadEffect( idLexer &src, idSoundEffect *effect ) {
	idToken name, token;

	if ( !src.ReadToken( &token ) )
		return false;

	// reverb effect
	if ( token != "reverb" ) {
		// other effect (not supported at the moment)
		src.Error( "idEFXFile::ReadEffect: Unknown effect definition" );

		return false;
	}

	src.ReadTokenOnLine( &token );
	name = token;

	if ( !src.ReadToken( &token ) )
		return false;

	if ( token != "{" ) {
		src.Error( "idEFXFile::ReadEffect: { not found, found %s", token.c_str() );
		return false;
	}

	idReverbParams &p = effect->params;
	p.SetDefaults();

	EFXprintf("Loading EFX effect '%s'\n", name.c_str());

	do {
		if ( !src.ReadToken( &token ) ) {
			src.Error( "idEFXFile::ReadEffect: EOF without closing brace" );
			return false;
		}

		if ( token == "}" ) {
			effect->name = name;
			break;
		}

		if ( token == "environment" ) {
			// <+KittyCat> the "environment" token should be ignored (efx has nothing equatable to it)
			src.ParseInt();
		} else if ( token == "environment size" ) {
			// The formula for density according to Creative's EFX-Util.lib:
			//    density = clamp(pow(size, 3) / 16, 0, 1)
			float size = src.ParseFloat();
			size = idMath::ClampFloat(0.0f, 1.0f, (size * size * size) / 16.0f);
			SetReverbParam( p, &idReverbParams::density, size, "density", false );
		} else if ( token == "environment diffusion" ) {
			SetReverbParam( p, &idReverbParams::diffusion, src.ParseFloat(), "diffusion", false );
		} else if ( token == "room" ) {
			SetReverbParam( p, &idReverbParams::gain, mB_to_gain( src.ParseInt() ), "gain", true );
		} else if ( token == "room hf" ) {
			SetReverbParam( p, &idReverbParams::gainHF, mB_to_gain( src.ParseInt() ), "gain hf", true );
		} else if ( token == "room lf" ) {
			SetReverbParam( p, &idReverbParams::gainLF, mB_to_gain( src.ParseInt() ), "gain lf", true );
		} else if ( token == "decay time" ) {
			SetReverbParam( p, &idReverbParams::decayTime, src.ParseFloat(), "decay time", false );
		} else if ( token == "decay hf ratio" ) {
			SetReverbParam( p, &idReverbParams::decayHFRatio, src.ParseFloat(), "decay hf ratio", false );
		} else if ( token == "decay lf ratio" ) {
			SetReverbParam( p, &idReverbParams::decayLFRatio, src.ParseFloat(), "decay lf ratio", false );
		} else if ( token == "reflections" ) {
			SetReverbParam( p, &idReverbParams::reflectionsGain, mB_to_gain( src.ParseInt() ), "reflections", true );
		} else if ( token == "reflections delay" ) {
			SetReverbParam( p, &idReverbParams::reflectionsDelay, src.ParseFloat(), "reflections delay", false );
		} else if ( token == "reflections pan" ) {
			float x = src.ParseFloat();
			float y = src.ParseFloat();
			float z = src.ParseFloat();
			SetReverbPan( p, p.reflectionsPan, x, y, z, "reflections pan" );
		} else if ( token == "reverb" ) {
			SetReverbParam( p, &idReverbParams::lateReverbGain, mB_to_gain( src.ParseInt() ), "reverb", true );
		} else if ( token == "reverb delay" ) {
			SetReverbParam( p, &idReverbParams::lateReverbDelay, src.ParseFloat(), "reverb delay", false );
		} else if ( token == "reverb pan" ) {
			float x = src.ParseFloat();
			float y = src.ParseFloat();
			float z = src.ParseFloat();
			SetReverbPan( p, p.lateReverbPan, x, y, z, "reverb pan" );
		} else if ( token == "echo time" ) {
			SetReverbParam( p, &idReverbParams::echoTime, src.ParseFloat(), "echo time", false );
		} else if ( token == "echo depth" ) {
			SetReverbParam( p, &idReverbParams::echoDepth, src.ParseFloat(), "echo depth", false );
		} else if ( token == "modulation time" ) {
			SetReverbParam( p, &idReverbParams::modulationTime, src.ParseFloat(), "modulation time", false );
		} else if ( token == "modulation depth" ) {
			SetReverbParam( p, &idReverbParams::modulationDepth, src.ParseFloat(), "modulation depth", false );
		} else if ( token == "air absorption hf" ) {
			SetReverbParam( p, &idReverbParams::airAbsorptionGainHF, mB_to_gain( src.ParseFloat() ), "air absorption hf", true );
		} else if ( token == "hf reference" ) {
			SetReverbParam( p, &idReverbParams::hfReference, src.ParseFloat(), "hf reference", false );
		} else if ( token == "lf reference" ) {
			SetReverbParam( p, &idReverbParams::lfReference, src.ParseFloat(), "lf reference", false );
		} else if ( token == "room rolloff factor" ) {
			SetReverbParam( p, &idReverbParams::roomRolloffFactor, src.ParseFloat(), "room rolloff factor", false );
		} else if ( token == "flags" ) {
			src.ReadTokenOnLine( &token );
			unsigned int flags = token.GetUnsignedIntValue();

			p.decayHFLimit = ( flags & 0x20 ) != 0;
			// the other SCALE flags have no equivalent in efx
		} else {
			src.ReadTokenOnLine( &token );
			src.Error( "idEFXFile::ReadEffect: Invalid parameter in reverb definition" );
		}
	} while ( 1 );

	return true;
}

/*
===============
idEFXFile::LoadFile
===============
*/
bool idEFXFile::LoadFile( const char *filename, bool OSPath ) {
	idLexer src( LEXFL_NOSTRINGCONCAT );
	idToken token;

	src.LoadFile( filename, OSPath );
	if ( !src.IsLoaded() ) {
		return false;
	}

	if ( !src.ExpectTokenString( "Version" ) ) {
		return false;
	}

	if ( src.ParseInt() != 1 ) {
		src.Error( "idEFXFile::LoadFile: Unknown file version" );
		return false;
	}

	while ( !src.EndOfFile() ) {
		idSoundEffect *effect = new idSoundEffect;

		if (ReadEffect(src, effect))
			effects.Append(effect);
		else
			delete effect;
	};

	return true;
}
