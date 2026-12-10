/*
===========================================================================

dhewm 3 on eacp - the network layer of the web build, which has none.

A wasm program in a page opens no socket of its own: there is no UDP in a
browser, and no listening. So this is sys/posix/posix_net.cpp's interface with
nothing behind it - every port fails to open, every packet is lost, every TCP
connection is refused - which is what the engine already copes with on a
machine without a network: single player runs, the multiplayer menus find no
servers. Addresses still parse and print, since the console and the session
code handle them whether or not anything is sent.

===========================================================================
*/

#include <stdlib.h>
#include <string.h>

#include "sys/platform.h"
#include "framework/Common.h"
#include "framework/CVarSystem.h"
#include "sys/sys_public.h"

idCVar net_ip( "net_ip", "localhost", CVAR_SYSTEM, "local IP address" );
idCVar net_port( "net_port", "", CVAR_SYSTEM | CVAR_INTEGER, "local IP port number" );

/*
=============
Sys_StringToNetAdr

Dotted quads and "localhost", with an optional :port. No DNS, which a page
cannot do on its own either.
=============
*/
bool Sys_StringToNetAdr( const char *s, netadr_t *a, bool doDNSResolve ) {
	(void)doDNSResolve;

	char copy[256];
	idStr::Copynz( copy, s, sizeof( copy ) );

	memset( a, 0, sizeof( *a ) );

	char *colon = strchr( copy, ':' );
	if ( colon ) {
		*colon = '\0';
		a->port = (unsigned short)atoi( colon + 1 );
	}

	if ( idStr::Icmp( copy, "localhost" ) == 0 ) {
		a->type = NA_LOOPBACK;
		return true;
	}

	unsigned int parts[4];
	char trailing;
	if ( sscanf( copy, "%u.%u.%u.%u%c", &parts[0], &parts[1], &parts[2], &parts[3], &trailing ) != 4 ) {
		a->type = NA_BAD;
		return false;
	}
	for ( int i = 0; i < 4; i++ ) {
		if ( parts[i] > 255 ) {
			a->type = NA_BAD;
			return false;
		}
		a->ip[i] = (unsigned char)parts[i];
	}
	a->type = NA_IP;
	return true;
}

/*
=============
Sys_NetAdrToString
=============
*/
const char *Sys_NetAdrToString( const netadr_t a ) {
	static char s[64];

	s[0] = '\0';
	if ( a.type == NA_LOOPBACK ) {
		if ( a.port ) {
			idStr::snPrintf( s, sizeof( s ), "localhost:%i", a.port );
		} else {
			idStr::snPrintf( s, sizeof( s ), "localhost" );
		}
	} else if ( a.type == NA_IP ) {
		idStr::snPrintf( s, sizeof( s ), "%i.%i.%i.%i:%i", a.ip[0], a.ip[1], a.ip[2], a.ip[3], a.port );
	}
	return s;
}

/*
==================
Sys_IsLANAddress
==================
*/
bool Sys_IsLANAddress( const netadr_t adr ) {
	return adr.type == NA_LOOPBACK;
}

/*
===================
Sys_CompareNetAdrBase

Compares without the port
===================
*/
bool Sys_CompareNetAdrBase( const netadr_t a, const netadr_t b ) {
	if ( a.type != b.type ) {
		return false;
	}
	if ( a.type == NA_LOOPBACK ) {
		return true;
	}
	if ( a.type == NA_IP ) {
		return memcmp( a.ip, b.ip, sizeof( a.ip ) ) == 0;
	}
	return false;
}

void Sys_InitNetworking( void ) {
	common->Printf( "No networking in the browser: multiplayer is not available\n" );
}

void Sys_ShutdownNetworking( void ) {
}

/*
===============================================================================

	idPort - a UDP port that never opens

===============================================================================
*/

idPort::idPort() {
	netSocket = 0;
	packetsRead = bytesRead = packetsWritten = bytesWritten = 0;
	memset( &bound_to, 0, sizeof( bound_to ) );
}

idPort::~idPort() {
	Close();
}

void idPort::Close() {
	netSocket = 0;
	memset( &bound_to, 0, sizeof( bound_to ) );
}

bool idPort::InitForPort( int portNumber ) {
	(void)portNumber;
	return false;
}

bool idPort::GetPacket( netadr_t &from, void *data, int &size, int maxSize ) {
	(void)from; (void)data; (void)maxSize;
	size = 0;
	return false;
}

bool idPort::GetPacketBlocking( netadr_t &from, void *data, int &size, int maxSize, int timeout ) {
	(void)timeout;
	return GetPacket( from, data, size, maxSize );
}

void idPort::SendPacket( const netadr_t to, const void *data, int size ) {
	(void)to; (void)data; (void)size;
}

/*
===============================================================================

	idTCP - a connection that is always refused

===============================================================================
*/

idTCP::idTCP() {
	fd = 0;
	memset( &address, 0, sizeof( address ) );
}

idTCP::~idTCP() {
	Close();
}

bool idTCP::Init( const char *host, short port ) {
	(void)port;
	common->Printf( "idTCP::Init: no TCP connections in the browser (%s)\n", host );
	return false;
}

void idTCP::Close() {
	fd = 0;
}

int idTCP::Read( void *data, int size ) {
	(void)data; (void)size;
	return -1;
}

int idTCP::Write( void *data, int size ) {
	(void)data; (void)size;
	return -1;
}
