/*
*/

#ifndef __EFXLIBH
#define __EFXLIBH

#include "idlib/containers/List.h"
#include "idlib/Str.h"
#include "idlib/Lexer.h"
#include "idlib/Heap.h"
#include "framework/Common.h"
#include "sound/sound.h"

#define EFX_VERBOSE 0

#if EFX_VERBOSE
#define EFXprintf(...) do { common->Printf(__VA_ARGS__); } while (false)
#else
#define EFXprintf(...) do { } while (false)
#endif

#ifndef D3_SOUND_SOFTWARE_MIXER

struct idSoundEffect {
	idSoundEffect();
	~idSoundEffect();

	bool alloc();

	idStr name;
	ALuint effect;
};

#else

// the software mixer's reverb takes the preset's EAX reverb properties directly
struct idSoundEffect {
	bool alloc() { return true; }

	idStr name;
	idReverbParams params;
};

#endif

class idEFXFile {
public:
	idEFXFile();
	~idEFXFile();

#ifndef D3_SOUND_SOFTWARE_MIXER
	bool FindEffect( idStr &name, ALuint *effect );
#else
	bool FindEffect( idStr &name, const idSoundEffect **effect );
#endif
	bool LoadFile( const char *filename, bool OSPath = false );
	void Clear( void );

private:
	bool ReadEffect( idLexer &lexer, idSoundEffect *effect );

	idList<idSoundEffect *>effects;
};

#endif // __EFXLIBH
