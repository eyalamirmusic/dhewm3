/*
===========================================================================

dhewm 3 on eacp - the network layer every host with sockets shares.

idPort and the Sys_ network functions, on eacp's UDP socket and its list of
network interfaces. They used to be written twice, against BSD sockets and
getifaddrs (sys/posix/posix_net.cpp) and against Winsock and GetAdaptersInfo
(sys/win32/win_net.cpp); the web, which opens no socket of its own, keeps its
stub (sys/web/web_net.cpp).

What stays the engine's own is what is not socket code: netadr_t (IPv4 only)
and its strings, Sys_CompareNetAdrBase, the packet counters, and the
net_forceLatency / net_forceDrop lag simulation, which only Windows had and
every host has now.

===========================================================================
*/

#include <eacp/Network/Interfaces/NetworkInterfaces.h>
#include <eacp/Network/UDP/Socket.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "sys/platform.h"
#include "idlib/Str.h"
#include "framework/Common.h"
#include "framework/CVarSystem.h"
#include "sys/sys_public.h"

namespace UDP = eacp::UDP;
namespace NetworkInterfaces = eacp::NetworkInterfaces;

// "localhost" (or empty) binds every interface, as it always did: the name is
// historical, not a request for the loopback interface.
idCVar net_ip( "net_ip", "localhost", CVAR_SYSTEM, "local IP address" );
idCVar net_port( "net_port", "0", CVAR_SYSTEM | CVAR_INTEGER, "local IP port number" );
idCVar net_forceLatency( "net_forceLatency", "0", CVAR_SYSTEM | CVAR_INTEGER, "milliseconds latency" );
idCVar net_forceDrop( "net_forceDrop", "0", CVAR_SYSTEM | CVAR_INTEGER, "percentage packet loss" );

namespace {

// This machine's interfaces, as Sys_InitNetworking found them: what
// Sys_IsLANAddress compares against.
eacp::Vector<NetworkInterfaces::Interface> interfaces;

/*
==============================================================

	netadr_t <-> eacp

==============================================================
*/

bool IsLoopbackIP( const unsigned char ip[4] ) {
	return ip[0] == 127 && ip[1] == 0 && ip[2] == 0 && ip[3] == 1;
}

// 127.0.0.1 is NA_LOOPBACK and every other address NA_IP, as the sockets
// code made them.
void SetIP( netadr_t &a, const unsigned char ip[4], unsigned short port ) {
	memcpy( a.ip, ip, 4 );
	a.port = port;
	a.type = IsLoopbackIP( ip ) ? NA_LOOPBACK : NA_IP;
}

netadr_t ToNetAdr( const UDP::ResolvedAddress &address ) {
	netadr_t a;
	memset( &a, 0, sizeof( a ) );
	if ( address.family != UDP::Family::ipv4 ) {
		a.type = NA_BAD;
		return a;
	}
	SetIP( a, address.bytes.data(), address.port );
	return a;
}

UDP::ResolvedAddress ToResolved( const netadr_t &a ) {
	UDP::ResolvedAddress address;
	address.family = UDP::Family::ipv4;
	address.port = a.port;
	if ( a.type == NA_BROADCAST ) {
		address.bytes[0] = address.bytes[1] = address.bytes[2] = address.bytes[3] = 255;
	} else if ( a.type == NA_LOOPBACK && !a.ip[0] && !a.ip[1] && !a.ip[2] && !a.ip[3] ) {
		address.bytes[0] = 127;
		address.bytes[3] = 1;
	} else {
		memcpy( address.bytes.data(), a.ip, 4 );
	}
	return address;
}

// A strict dotted quad, "192.168.1.20".
bool ParseDottedQuad( const char *s, unsigned char ip[4] ) {
	unsigned int parts[4];
	char trailing;
	if ( sscanf( s, "%u.%u.%u.%u%c", &parts[0], &parts[1], &parts[2], &parts[3], &trailing ) != 4 ) {
		return false;
	}
	for ( int i = 0; i < 4; i++ ) {
		if ( parts[i] > 255 ) {
			return false;
		}
		ip[i] = (unsigned char)parts[i];
	}
	return true;
}

// Splits "host:port" in buf, which gets the host. False if there is no port.
bool ExtractPort( const char *src, char *buf, int bufsize, int *port ) {
	idStr::Copynz( buf, src, bufsize );
	char *p = strchr( buf, ':' );
	if ( !p ) {
		return false;
	}
	*p = '\0';
	*port = (int)strtol( p + 1, NULL, 10 );
	return true;
}

bool RandomDrop() {
	return net_forceDrop.GetInteger() > 0 && rand() < net_forceDrop.GetInteger() * ( RAND_MAX / 100 );
}

bool IsDue( unsigned int queuedAt ) {
	return (int)( Sys_Milliseconds() - queuedAt ) >= net_forceLatency.GetInteger();
}

} // namespace

/*
==============================================================

	The socket behind an idPort, and its lag queues

==============================================================
*/

struct idPortSocket {
	struct Delayed {
		netadr_t			address;
		std::vector<char>	data;
		unsigned int		queuedAt;
	};

	explicit idPortSocket( UDP::Socket bound ) : socket( std::move( bound ) ) {}

	// A datagram straight off the socket into data: nothing waits when
	// timeout is negative, otherwise up to timeout milliseconds. A datagram
	// that does not fit is dropped, as it always was.
	bool Read( netadr_t &from, void *data, int &size, int maxSize, int timeout );

	UDP::Socket			socket;
	std::deque<Delayed>	sendQueue;
	std::deque<Delayed>	receiveQueue;
};

bool idPortSocket::Read( netadr_t &from, void *data, int &size, int maxSize, int timeout ) {
	for ( ;; ) {
		try {
			if ( timeout < 0 ) {
				auto received = socket.tryReceive( eacp::Span<char>( (char *)data, maxSize ) );
				if ( !received ) {
					return false;
				}
				from = ToNetAdr( received->sender );
				if ( received->truncated || (int)received->size >= maxSize ) {
					common->DPrintf( "idPort::GetPacket: oversize packet from %s\n", Sys_NetAdrToString( from ) );
					continue;
				}
				size = (int)received->size;
				return true;
			}

			socket.setReceiveTimeout( eacp::Time::MS { timeout } );
			UDP::Datagram datagram = socket.receive();
			timeout = -1;

			netadr_t sender;
			memset( &sender, 0, sizeof( sender ) );
			sender.type = NA_BAD;
			unsigned char ip[4];
			if ( ParseDottedQuad( datagram.sender.host.c_str(), ip ) ) {
				SetIP( sender, ip, datagram.sender.port );
			}
			from = sender;
			if ( (int)datagram.bytes.size() >= maxSize ) {
				common->DPrintf( "idPort::GetPacketBlocking: oversize packet from %s\n", Sys_NetAdrToString( from ) );
				continue;
			}
			memcpy( data, datagram.bytes.data(), datagram.bytes.size() );
			size = (int)datagram.bytes.size();
			return true;
		} catch ( const UDP::TimeoutError & ) {
			return false;
		} catch ( const UDP::Error &error ) {
			common->DPrintf( "idPort::GetPacket: %s\n", error.what() );
			return false;
		}
	}
}

/*
==============================================================

	idPort

==============================================================
*/

idPort::idPort() {
	netSocket = NULL;
	packetsRead = bytesRead = packetsWritten = bytesWritten = 0;
	memset( &bound_to, 0, sizeof( bound_to ) );
}

idPort::~idPort() {
	Close();
}

void idPort::Close() {
	delete netSocket;
	netSocket = NULL;
	memset( &bound_to, 0, sizeof( bound_to ) );
}

/*
==================
idPort::InitForPort

Binds net_ip - every interface when it is "localhost" or empty - on
portNumber, or on a port the OS picks for PORT_ANY. Broadcast capable, for
the LAN server scan.
==================
*/
bool idPort::InitForPort( int portNumber ) {
	Close();

	const char *ip = net_ip.GetString();
	UDP::Options options;
	options.broadcast = true;
	if ( !ip || !ip[0] || !idStr::Icmp( ip, "localhost" ) ) {
		options.bindTo = eacp::BindInterface::any;
		ip = "localhost";
	} else {
		options.bindAddress = ip;
	}

	const std::uint16_t port = portNumber == PORT_ANY ? 0 : (std::uint16_t)portNumber;
	common->Printf( "Opening IP socket: %s:%i\n", ip, portNumber );

	try {
		netSocket = new idPortSocket( UDP::Socket::bind( port, options ) );
	} catch ( const UDP::Error &error ) {
		common->Printf( "ERROR: idPort::InitForPort: %s\n", error.what() );
		return false;
	}

	// What the OS actually bound: the port PORT_ANY got, and the address,
	// which is 0.0.0.0 when every interface is bound.
	const UDP::Address local = netSocket->socket.localAddress();
	unsigned char localIP[4] = { 0, 0, 0, 0 };
	ParseDottedQuad( local.host.c_str(), localIP );
	SetIP( bound_to, localIP, local.port );
	return true;
}

/*
==================
idPort::GetPacket

Every datagram waiting is read; with net_forceLatency set they queue, and
come out once they are that old. net_forceDrop loses that share of them.
==================
*/
static bool GetPacketFrom( idPortSocket &port, int &packetsRead, int &bytesRead,
		netadr_t &from, void *data, int &size, int maxSize, int timeout ) {
	while ( port.Read( from, data, size, maxSize, timeout ) ) {
		timeout = -1;

		if ( RandomDrop() ) {
			continue;
		}

		packetsRead++;
		bytesRead += size;

		if ( net_forceLatency.GetInteger() <= 0 && port.receiveQueue.empty() ) {
			return true;
		}

		const char *bytes = (const char *)data;
		port.receiveQueue.push_back( { from, std::vector<char>( bytes, bytes + size ), Sys_Milliseconds() } );
	}

	if ( port.receiveQueue.empty() || !IsDue( port.receiveQueue.front().queuedAt ) ) {
		return false;
	}

	idPortSocket::Delayed &msg = port.receiveQueue.front();
	bool fits = (int)msg.data.size() <= maxSize;
	if ( fits ) {
		memcpy( data, msg.data.data(), msg.data.size() );
		size = (int)msg.data.size();
		from = msg.address;
	}
	port.receiveQueue.pop_front();
	return fits;
}

bool idPort::GetPacket( netadr_t &from, void *data, int &size, int maxSize ) {
	if ( !netSocket ) {
		return false;
	}
	return GetPacketFrom( *netSocket, packetsRead, bytesRead, from, data, size, maxSize, -1 );
}

/*
==================
idPort::GetPacketBlocking

Waits up to timeout milliseconds for a packet; a timeout of zero or less
does not wait at all.
==================
*/
bool idPort::GetPacketBlocking( netadr_t &from, void *data, int &size, int maxSize, int timeout ) {
	if ( !netSocket ) {
		return false;
	}
	if ( GetPacket( from, data, size, maxSize ) ) {
		return true;
	}
	if ( timeout <= 0 ) {
		return false;
	}
	return GetPacketFrom( *netSocket, packetsRead, bytesRead, from, data, size, maxSize, timeout );
}

/*
==================
idPort::SendPacket
==================
*/
static void SendNow( idPortSocket &port, const netadr_t &to, const void *data, int size ) {
	try {
		port.socket.sendTo( ToResolved( to ), std::string_view( (const char *)data, (size_t)size ) );
	} catch ( const UDP::Error &error ) {
		// some links do not allow broadcasts, which is no news
		if ( to.type != NA_BROADCAST ) {
			common->Printf( "idPort::SendPacket ERROR: to %s: %s\n", Sys_NetAdrToString( to ), error.what() );
		}
	}
}

void idPort::SendPacket( const netadr_t to, const void *data, int size ) {
	if ( to.type == NA_BAD ) {
		common->Warning( "idPort::SendPacket: bad address type NA_BAD - ignored" );
		return;
	}

	if ( !netSocket ) {
		return;
	}

	packetsWritten++;
	bytesWritten += size;

	if ( RandomDrop() ) {
		return;
	}

	idPortSocket &port = *netSocket;
	if ( net_forceLatency.GetInteger() <= 0 && port.sendQueue.empty() ) {
		SendNow( port, to, data, size );
		return;
	}

	const char *bytes = (const char *)data;
	port.sendQueue.push_back( { to, std::vector<char>( bytes, bytes + size ), Sys_Milliseconds() } );

	while ( !port.sendQueue.empty() && IsDue( port.sendQueue.front().queuedAt ) ) {
		const idPortSocket::Delayed &msg = port.sendQueue.front();
		SendNow( port, msg.address, msg.data.data(), (int)msg.data.size() );
		port.sendQueue.pop_front();
	}
}

/*
==============================================================

	Addresses

==============================================================
*/

/*
=============
Sys_StringToNetAdr

A dotted quad, or with doDNSResolve a host name, either with an optional
:port.
=============
*/
bool Sys_StringToNetAdr( const char *s, netadr_t *a, bool doDNSResolve ) {
	char buf[256];
	int port = 0;
	unsigned char ip[4] = { 0, 0, 0, 0 };

	memset( a, 0, sizeof( *a ) );

	if ( s[0] >= '0' && s[0] <= '9' ) {
		if ( !ParseDottedQuad( s, ip ) ) {
			if ( !ExtractPort( s, buf, sizeof( buf ), &port ) || !ParseDottedQuad( buf, ip ) ) {
				return false;
			}
		}
	} else if ( doDNSResolve ) {
		// remove the port first, otherwise the DNS gets confused into multiple timeouts
		ExtractPort( s, buf, sizeof( buf ), &port );
		try {
			const auto found = UDP::resolve( UDP::Address { buf, 0 }, UDP::Family::ipv4 );
			memcpy( ip, found[0].bytes.data(), 4 );
		} catch ( const UDP::Error & ) {
			return false;
		}
	}
	// else: a name not to be looked up is 0.0.0.0, as it always was

	SetIP( *a, ip, (unsigned short)port );
	return true;
}

/*
=============
Sys_NetAdrToString
=============
*/
const char *Sys_NetAdrToString( const netadr_t a ) {
	static int index = 0;
	static char buf[4][64];	// a few in one printf
	char *s = buf[index];
	index = ( index + 1 ) & 3;

	s[0] = '\0';
	if ( a.type == NA_LOOPBACK ) {
		if ( a.port ) {
			idStr::snPrintf( s, 64, "localhost:%i", a.port );
		} else {
			idStr::snPrintf( s, 64, "localhost" );
		}
	} else if ( a.type == NA_IP ) {
		idStr::snPrintf( s, 64, "%i.%i.%i.%i:%i", a.ip[0], a.ip[1], a.ip[2], a.ip[3], a.port );
	}
	return s;
}

/*
==================
Sys_IsLANAddress

Loopback, or on the subnet of one of this machine's interfaces.
==================
*/
bool Sys_IsLANAddress( const netadr_t adr ) {
#if ID_NOLANADDRESS
	common->Printf( "Sys_IsLANAddress: ID_NOLANADDRESS\n" );
	return false;
#endif

	if ( adr.type == NA_LOOPBACK ) {
		return true;
	}

	if ( adr.type != NA_IP ) {
		return false;
	}

	char host[16];
	idStr::snPrintf( host, sizeof( host ), "%i.%i.%i.%i", adr.ip[0], adr.ip[1], adr.ip[2], adr.ip[3] );
	return NetworkInterfaces::isOnLocalSubnet( host, interfaces );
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

	common->Printf( "Sys_CompareNetAdrBase: bad address type\n" );
	return false;
}

/*
====================
Sys_InitNetworking

Lists this machine's IPv4 interfaces, for Sys_IsLANAddress. eacp starts
whatever the OS needs started (Winsock) on its own.
====================
*/
void Sys_InitNetworking( void ) {
	interfaces.clear();

	for ( const auto &found : NetworkInterfaces::list() ) {
		if ( !found.isUp ) {
			continue;
		}

		NetworkInterfaces::Interface ipv4 = found;
		ipv4.addresses.clear();
		for ( const auto &address : found.addresses ) {
			if ( address.family != eacp::IPFamily::ipv4 ) {
				continue;
			}
			if ( found.isLoopback ) {
				common->Printf( "found interface %s - loopback\n", found.name.c_str() );
			} else {
				common->Printf( "found interface %s - %s/%s\n", found.name.c_str(), address.address.c_str(), address.netmask.c_str() );
			}
			ipv4.addresses.add( address );
		}

		if ( !ipv4.addresses.empty() ) {
			interfaces.add( ipv4 );
		}
	}
}

void Sys_ShutdownNetworking( void ) {
	interfaces.clear();
}
