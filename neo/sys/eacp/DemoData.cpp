#include "DemoData.h"
#include "GameData.h"

#include <eacp/Core/App/AppEnvironment.h>
#include <eacp/Core/Utils/File.h>
#include <eacp/Core/Utils/StdPath.h>
#include <eacp/Network/OnlineResource/OnlineResource.h>
#include <eacp/Network/OnlineResource/OnlineResources.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <unistd.h>
#endif

#include "sys/platform.h"
#include "framework/Common.h"
#include "sys/sys_public.h"

// Last, and without the zlib-compatible names: those are macros - crc32,
// compress, inflate - and would rename anything of the same name included after.
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include <miniz.h>

namespace dhewm3
{
namespace
{
// The installer CMake/DemoData.cmake fetched, and the same file. It pinned the
// SHA-256; OnlineResource has nothing to check a hash with, so what holds a
// download to this file here is its size and gzip's own checksum, below.
constexpr auto installerUrl = "https://files.holarse-linuxgaming.de/native/Spiele/"
                              "Doom%203/Demo/doom3-linux-1.1.1286-demo.x86.run";

// Changing it makes OnlineResource download again whatever is on disk.
constexpr auto installerVersion = "1.1.1286";

// Where the payload is. makeself 2.1.4 wrote the installer as a 373-line shell
// script, 8766 bytes of it, followed by one gzip'd tar that runs to the end of
// the file; the script's header says as much, in `offset=`head -n 373 "$0" |
// wc -c`` and `filesizes="485248552"`. Constants rather than parsed out of the
// script, because this reads the one file and no other.
constexpr std::int64_t payloadOffset = 8766;
constexpr std::int64_t payloadSize = 485248552;

// The entry the engine wants, named as the tar names it - which is also where it
// goes under the Resources folder, because demo/ is the game directory the
// engine falls back to when base/ has no default.cfg (idFileSystemLocal::Init).
constexpr auto pk4Entry = "demo/demo00.pk4";

FilePath pk4Path(const FilePath& directory)
{
    return directory / pk4Entry;
}

// The value the last `+set <name> <value>` on the command line gives the cvar,
// which is the one idCommonLocal::StartupVariable leaves it holding. Empty when
// the command line does not set it.
std::string commandLineValue(const char* name)
{
    const auto& args = Apps::getAppEnvironment().commandLineArgs;
    auto value = std::string {};

    for (std::size_t i = 1; i + 2 < args.size(); ++i)
        if (args[i] == "+set" && idStr::Icmp(args[i + 1].c_str(), name) == 0)
            value = args[i + 2];

    return value;
}

// A base/ with a pk4 in it - the retail game, however it was patched - or the
// demo's own demo/demo00.pk4.
bool hasGameData(const std::string& root)
{
    if (root.empty())
        return false;

    const auto path = toStdPath(FilePath {root});
    auto error = std::error_code {};

    if (std::filesystem::is_regular_file(path / "demo" / "demo00.pk4", error))
        return true;

    for (auto it = std::filesystem::directory_iterator {path / "base", error};
         !error && it != std::filesystem::directory_iterator {};
         it.increment(error))
    {
        const auto extension = it->path().extension();

        if (extension == ".pk4" || extension == ".PK4")
            return true;
    }

    return false;
}

// Whether the engine will find game data without being told where. It looks
// under fs_basepath and fs_cdpath, and they are taken here the way
// idFileSystemLocal::Init takes them: the command line's +set first, and
// Sys_GetPath's answer for the base path when the command line has none.
//
// This runs before common->Init, which Sys_GetPath does not mind: the warnings
// it prints on Windows go through idCommonLocal::VPrintf, which drops anything
// printed before the cvar system is up.
//
// `chosen` is the base path GameData.h saved (the player's own Doom 3), which
// goes in front of the command line: the command line's still wins over it.
bool engineFindsGameData(const std::string& chosen)
{
    auto basepath = commandLineValue("fs_basepath");

    if (basepath.empty())
        basepath = chosen;

    if (basepath.empty())
    {
        auto path = idStr {};

        if (Sys_GetPath(PATH_BASE, path))
            basepath = path.c_str();
    }

    return hasGameData(basepath) || hasGameData(commandLineValue("fs_cdpath"));
}

// Walks a tar archive handed over in whatever pieces inflate produces, and
// writes one regular file out of it. Old-style and ustar headers agree on the
// three fields this needs - the name, the octal size and the type - and every
// other entry is stepped over unread.
class TarEntryWriter
{
public:
    TarEntryWriter(std::string wantedName, std::filesystem::path destinationPath)
        : wanted(std::move(wantedName))
        , destination(std::move(destinationPath))
    {
    }

    // False as soon as anything has gone wrong, and error() says what.
    bool write(const unsigned char* data, std::size_t size)
    {
        while (size > 0 && problem.empty() && !ended)
        {
            auto count = std::size_t {0};

            if (remaining > 0)
            {
                count = (std::size_t) std::min<std::uint64_t>(remaining, size);
                remaining -= count;

                if (out.is_open())
                    writeData(data, count);
            }
            else if (padding > 0)
            {
                count = (std::size_t) std::min<std::uint64_t>(padding, size);
                padding -= count;
            }
            else
            {
                count = std::min(sizeof(header) - filled, size);
                std::memcpy(header + filled, data, count);
                filled += count;

                if (filled == sizeof(header))
                    readHeader();
            }

            data += count;
            size -= count;
        }

        return problem.empty();
    }

    // Once the archive is over: whether the entry was in it, and written whole.
    bool finish()
    {
        if (problem.empty() && !found)
            problem = "The demo installer has no " + wanted + " in it.";
        else if (problem.empty() && out.is_open())
            problem = "The demo installer ends partway through " + wanted + ".";

        return problem.empty();
    }

    const std::string& error() const { return problem; }

private:
    void writeData(const unsigned char* data, std::size_t count)
    {
        if (!out.write((const char*) data, (std::streamsize) count))
        {
            problem = "Could not write " + wanted + ".";
            return;
        }

        if (remaining == 0)
        {
            out.close();

            if (out.fail())
                problem = "Could not write " + wanted + ".";
        }
    }

    void readHeader()
    {
        filled = 0;

        // An all-zero block is the end of the archive. What follows it is more
        // zeros, out to the record size tar rounded the archive to.
        if (std::all_of(std::begin(header),
                        std::end(header),
                        [](unsigned char byte) { return byte == 0; }))
        {
            ended = true;
            return;
        }

        const auto* nameEnd = std::find(header, header + 100, (unsigned char) 0);
        const auto name = std::string {(const char*) header, (std::size_t) (nameEnd - header)};
        const auto size = octal(header + 124, 12);
        const auto type = header[156];

        remaining = size;
        padding = (512 - size % 512) % 512;

        if (name != wanted || (type != '0' && type != '\0'))
            return;

        found = true;
        out.open(destination, std::ios::binary | std::ios::trunc);

#ifdef __EMSCRIPTEN__
        // The in-memory file system grows a file an eighth at a time, copying
        // it each time - some fifty copies of up to 460 MB, and twice the
        // file's size held at the last one. Sized once up front instead, the
        // writes land in place.
        if (out && truncate(destination.c_str(), (off_t) size) != 0)
            problem = "Not enough memory for " + wanted + ".";
#endif

        if (!out)
            problem = "Could not create " + wanted + ".";
        else if (size == 0)
            out.close();
    }

    static std::uint64_t octal(const unsigned char* field, std::size_t size)
    {
        auto value = std::uint64_t {0};
        auto i = std::size_t {0};

        while (i < size && field[i] == ' ')
            ++i;

        for (; i < size && field[i] >= '0' && field[i] <= '7'; ++i)
            value = value * 8 + (std::uint64_t) (field[i] - '0');

        return value;
    }

    std::string wanted;
    std::filesystem::path destination;
    std::ofstream out;
    std::string problem;

    unsigned char header[512] {};
    std::size_t filled = 0;
    std::uint64_t remaining = 0;
    std::uint64_t padding = 0;
    bool found = false;
    bool ended = false;
};

std::uint32_t littleEndian32(const unsigned char* bytes)
{
    return (std::uint32_t) bytes[0] | (std::uint32_t) bytes[1] << 8
           | (std::uint32_t) bytes[2] << 16 | (std::uint32_t) bytes[3] << 24;
}

// Inflates the installer's payload, walks the tar inside it for pk4Entry and
// writes that to `destination`, and holds the whole of the inflated stream to
// the CRC-32 and length gzip stores after it - which is what stands between a
// corrupt download and a corrupt pk4. Empty when the pk4 is written, and what
// went wrong when it is not.
std::string unpackPayload(const FilePath& installer,
                          const std::filesystem::path& destination,
                          std::atomic<std::int64_t>& progress,
                          const std::atomic<bool>& cancelled)
{
    const auto source = toStdPath(installer);
    auto error = std::error_code {};
    const auto size = std::filesystem::file_size(source, error);

    if (error || size != (std::uintmax_t) (payloadOffset + payloadSize))
        return "The download is not the size of the demo installer.";

    auto in = std::ifstream {source, std::ios::binary};
    in.seekg(payloadOffset);

    // RFC 1952's member header, with none of the optional fields: gzip read this
    // one from a pipe, so there was no file name to store.
    unsigned char header[10] {};

    if (!in.read((char*) header, sizeof(header)) || header[0] != 0x1f
        || header[1] != 0x8b || header[2] != 8 || header[3] != 0)
        return "The download is not the demo installer.";

    auto stream = mz_stream {};

    // Negative window bits: a raw deflate stream, since the header above was
    // gzip's rather than the zlib one miniz would otherwise expect.
    if (mz_inflateInit2(&stream, -MZ_DEFAULT_WINDOW_BITS) != MZ_OK)
        return "Could not start inflating the demo installer.";

    struct InflateEnd
    {
        mz_stream& stream;
        ~InflateEnd() { mz_inflateEnd(&stream); }
    } inflateEnd {stream};

    auto tar = TarEntryWriter {pk4Entry, destination};
    auto input = std::vector<unsigned char>(1 << 20);
    auto output = std::vector<unsigned char>(1 << 20);
    auto checksum = (mz_ulong) MZ_CRC32_INIT;
    auto length = std::uint64_t {0};
    auto status = (int) MZ_OK;

    while (status != MZ_STREAM_END)
    {
        if (cancelled)
            return "Cancelled.";

        if (stream.avail_in == 0)
        {
            in.read((char*) input.data(), (std::streamsize) input.size());

            if (in.gcount() <= 0)
                return "The demo installer ends partway through.";

            stream.next_in = input.data();
            stream.avail_in = (unsigned int) in.gcount();
        }

        stream.next_out = output.data();
        stream.avail_out = (unsigned int) output.size();
        status = mz_inflate(&stream, MZ_NO_FLUSH);

        if (status != MZ_OK && status != MZ_STREAM_END && status != MZ_BUF_ERROR)
        {
            const auto* message = mz_error(status);
            return std::string {"The demo installer is corrupt ("}
                   + (message != nullptr ? message : "inflate failed") + ").";
        }

        const auto produced = output.size() - stream.avail_out;
        checksum = mz_crc32(checksum, output.data(), produced);
        length += produced;

        if (!tar.write(output.data(), produced))
            return tar.error();

        progress = (std::int64_t) stream.total_in;
    }

    // The eight bytes after the deflate stream: the CRC-32 of everything it
    // inflated to, then its length modulo 2^32.
    unsigned char trailer[8] {};
    const auto buffered = std::min<std::size_t>(stream.avail_in, sizeof(trailer));
    std::memcpy(trailer, stream.next_in, buffered);

    if (buffered < sizeof(trailer)
        && !in.read((char*) trailer + buffered,
                    (std::streamsize) (sizeof(trailer) - buffered)))
        return "The demo installer ends before its checksum.";

    if (littleEndian32(trailer) != (std::uint32_t) checksum
        || littleEndian32(trailer + 4) != (std::uint32_t) length)
        return "The download is corrupt: it does not match its own checksum.";

    if (!tar.finish())
        return tar.error();

    return {};
}

// unpackPayload into a .part beside the pk4, renamed into place only once it is
// whole, so a pk4 the engine finds is never half of one however the unpack
// ended - a quit halfway through included.
std::string unpack(const FilePath& installer,
                   const FilePath& target,
                   std::atomic<std::int64_t>& progress,
                   const std::atomic<bool>& cancelled)
{
    const auto destination = toStdPath(target);
    auto part = destination;
    part += ".part";

    auto error = std::error_code {};
    std::filesystem::create_directories(destination.parent_path(), error);

    auto result = unpackPayload(installer, part, progress, cancelled);

    if (result.empty())
    {
        std::filesystem::rename(part, destination, error);

        if (error)
            result = "Could not move demo00.pk4 into place: " + error.message();
    }

    if (!result.empty())
        std::filesystem::remove(part, error);

    return result;
}
} // namespace

#ifdef __EMSCRIPTEN__

// Where the browser fetches the installer from. The host above sends no CORS
// headers, so a page cannot read it directly: the default is the build's
// DHEWM3_WEB_DEMO_URL (a CMake cache variable, normally the Cloudflare Worker
// in tools/web-proxy/ that relays exactly that one file with CORS headers),
// and the page can override it at run time without a rebuild - see
// dhewm3_demo_resolve_url in sys/web/DemoFetch.js.
#ifndef DHEWM3_WEB_DEMO_URL
#define DHEWM3_WEB_DEMO_URL ""
#endif

extern "C"
{
// sys/web/DemoFetch.js
char* dhewm3_demo_resolve_url(const char* defaultUrl, const char* originalUrl);
void dhewm3_demo_fetch_start(const char* url);
void dhewm3_demo_fetch_abort();

// sys/web/Storage.js
int dhewm3_demo_cache_matches(const char* path, const char* version);
void dhewm3_demo_cache_store(const char* path, const char* version);
}

// The installer as a stream: the makeself script skipped, the gzip header
// checked, the deflate stream inflated into the tar walker as each piece of it
// arrives, and the gzip trailer held against what came out - the same checks
// unpackPayload makes on a file, made on bytes that are never stored.
struct DemoWebStream
{
    enum class Phase
    {
        script,
        gzipHeader,
        deflate,
        trailer,
        done
    };

    DemoWebStream(DemoData& ownerToUse, const std::filesystem::path& destinationPath)
        : owner(ownerToUse)
        , destination(destinationPath)
        , part(std::filesystem::path(destinationPath) += ".part")
        , tar(pk4Entry, part)
    {
        output.resize(1 << 20);
    }

    ~DemoWebStream()
    {
        if (inflating)
            mz_inflateEnd(&stream);
    }

    // False once the stream is no good, and problem says why.
    bool feed(const unsigned char* data, std::size_t size)
    {
        received += (std::int64_t) size;

        while (size > 0 && problem.empty())
        {
            auto count = std::size_t {0};

            switch (phase)
            {
                case Phase::script:
                    count = (std::size_t) std::min<std::int64_t>(
                        payloadOffset - skipped, (std::int64_t) size);
                    skipped += (std::int64_t) count;

                    if (skipped == payloadOffset)
                        phase = Phase::gzipHeader;
                    break;

                case Phase::gzipHeader:
                    count = std::min(sizeof(header) - headerFilled, size);
                    std::memcpy(header + headerFilled, data, count);
                    headerFilled += count;

                    if (headerFilled == sizeof(header))
                        startInflating();
                    break;

                case Phase::deflate:
                    count = inflate(data, size);
                    break;

                case Phase::trailer:
                    count = std::min(sizeof(trailer) - trailerFilled, size);
                    std::memcpy(trailer + trailerFilled, data, count);
                    trailerFilled += count;

                    if (trailerFilled == sizeof(trailer))
                        checkTrailer();
                    break;

                case Phase::done:
                    // Whatever follows the gzip member: nothing, in the one
                    // installer this reads, and the size check says so.
                    count = size;
                    break;
            }

            data += count;
            size -= count;
        }

        return problem.empty();
    }

    // Once the transfer has ended without an error of its own.
    void finish()
    {
        if (!problem.empty())
            return;

        if (received != payloadOffset + payloadSize)
            problem = "The download is not the size of the demo installer ("
                      + std::to_string(received) + " bytes).";
        else if (phase != Phase::done)
            problem = "The demo installer ends partway through.";
        else
        {
            auto error = std::error_code {};
            std::filesystem::rename(part, destination, error);

            if (error)
                problem = "Could not move demo00.pk4 into place: " + error.message();
        }
    }

    void discard()
    {
        auto error = std::error_code {};
        std::filesystem::remove(part, error);
    }

    DemoData& owner;
    std::filesystem::path destination;
    std::filesystem::path part;
    std::string url;
    std::string problem;
    std::int64_t received = 0;

private:
    void startInflating()
    {
        if (header[0] != 0x1f || header[1] != 0x8b || header[2] != 8 || header[3] != 0)
        {
            problem = "The download is not the demo installer.";
            return;
        }

        stream = mz_stream {};

        if (mz_inflateInit2(&stream, -MZ_DEFAULT_WINDOW_BITS) != MZ_OK)
        {
            problem = "Could not start inflating the demo installer.";
            return;
        }

        inflating = true;
        phase = Phase::deflate;
    }

    // Inflates as much of one piece as belongs to the deflate stream and
    // returns how much that was: all of it, unless the stream ends inside it.
    std::size_t inflate(const unsigned char* data, std::size_t size)
    {
        stream.next_in = data;
        stream.avail_in = (unsigned int) size;

        while (true)
        {
            stream.next_out = output.data();
            stream.avail_out = (unsigned int) output.size();

            const auto status = mz_inflate(&stream, MZ_NO_FLUSH);

            if (status != MZ_OK && status != MZ_STREAM_END && status != MZ_BUF_ERROR)
            {
                const auto* message = mz_error(status);
                problem = std::string {"The demo installer is corrupt ("}
                          + (message != nullptr ? message : "inflate failed") + ").";
                return size;
            }

            const auto produced = output.size() - stream.avail_out;
            checksum = mz_crc32(checksum, output.data(), produced);
            length += produced;

            if (produced > 0 && !tar.write(output.data(), produced))
            {
                problem = tar.error();
                return size;
            }

            if (status == MZ_STREAM_END)
            {
                mz_inflateEnd(&stream);
                inflating = false;
                phase = Phase::trailer;
                return size - stream.avail_in;
            }

            // Out of input, and the output buffer was not filled: all of this
            // piece is in, and the next one is needed.
            if (stream.avail_in == 0 && stream.avail_out > 0)
                return size;
        }
    }

    void checkTrailer()
    {
        phase = Phase::done;

        if (littleEndian32(trailer) != (std::uint32_t) checksum
            || littleEndian32(trailer + 4) != (std::uint32_t) length)
            problem = "The download is corrupt: it does not match its own checksum.";
        else if (!tar.finish())
            problem = tar.error();
    }

    Phase phase = Phase::script;
    std::int64_t skipped = 0;
    unsigned char header[10] {};
    std::size_t headerFilled = 0;
    unsigned char trailer[8] {};
    std::size_t trailerFilled = 0;

    mz_stream stream {};
    bool inflating = false;
    std::vector<unsigned char> output;
    mz_ulong checksum = MZ_CRC32_INIT;
    std::uint64_t length = 0;

    TarEntryWriter tar;
};

namespace
{
// The one DemoData whose stream DemoFetch.js is feeding. There is only ever
// one: the view makes it on its first refresh and keeps it.
DemoWebStream* activeWebStream = nullptr;
} // namespace

// The JS side of the stream calls these (sys/web/DemoFetch.js). Each piece is
// handled in the call - inflated and written - so the fetch reads its next
// piece only once this one is done, and a fast server cannot outrun memory.
extern "C" EMSCRIPTEN_KEEPALIVE int dhewm3_demo_fetch_chunk(const unsigned char* data, int size)
{
    if (activeWebStream == nullptr)
        return 0;

    return activeWebStream->feed(data, (std::size_t) size) ? 1 : 0;
}

extern "C" EMSCRIPTEN_KEEPALIVE void dhewm3_demo_fetch_done(const char* error)
{
    if (activeWebStream == nullptr)
        return;

    auto& stream = *activeWebStream;

    if (stream.problem.empty())
    {
        if (error != nullptr)
            stream.problem = std::string {"The download failed: "} + error;
        else
            stream.finish();
    }

    stream.owner.webFinished(stream.problem);
}

void DemoData::webFinished(std::string error)
{
    activeWebStream = nullptr;

    if (!error.empty())
    {
        webStream->discard();
        const auto url = webStream->url;
        webStream.reset();

        fail(error + " (from " + url + ")");
        return;
    }

    webStream.reset();
    Sys_Printf("Unpacked the Doom 3 demo to %s\n", pk4Path(directory).c_str());
    current = Stage::ready;

    // Checked whole by now, so a copy in the browser's storage is safe to start
    // from on the next visit.
    dhewm3_demo_cache_store(pk4Path(directory).c_str(), installerVersion);
}

#endif // __EMSCRIPTEN__

namespace
{
// The value `+set <name> <value>` in `arguments` gives, or nothing.
std::string argumentValue(const std::vector<std::string>& arguments, const char* name)
{
    for (std::size_t i = 0; i + 2 < arguments.size(); ++i)
        if (arguments[i] == "+set" && arguments[i + 1] == name)
            return arguments[i + 2];

    return {};
}
} // namespace

DemoData::DemoData()
    : chosenArguments(GameData::startupArguments())
{
#ifndef __EMSCRIPTEN__
    // The player chose the demo: what the engine would find by itself - a
    // retail install's registry entry or Steam's on Windows - is not wanted,
    // or "Switch to the demo" would land right back on the full game. Only a
    // +set fs_basepath on the command line still wins.
    const auto demoChosen = GameData::load().kind == GameData::Choice::Kind::demo
                            && commandLineValue("fs_basepath").empty();
#else
    const auto demoChosen = false;
#endif

    if (!demoChosen && engineFindsGameData(argumentValue(chosenArguments, "fs_basepath")))
    {
        // What it finds is the folder the player chose unless the command
        // line, or what is beside the app, says otherwise.
        if (!chosenArguments.empty() && commandLineValue("fs_basepath").empty())
            GameData::setSource(GameData::Source::saved);

        return;
    }

    chosenArguments.clear();

    usingDemo = true;

#ifdef __EMSCRIPTEN__
    // The page's in-memory file system, empty on every load but for the copy
    // of the pk4 sys/web/Storage.js may have put back from the browser's
    // storage before main(). One of another version is not used.
    directory = FilePath {"/dhewm3-demo"};

    if (File {pk4Path(directory)}.exists()
        && !dhewm3_demo_cache_matches(pk4Path(directory).c_str(), installerVersion))
    {
        auto error = std::error_code {};
        std::filesystem::remove(toStdPath(pk4Path(directory)), error);
    }
#else
    directory = OnlineResources::get().getDirectory();
#endif

    GameData::setSource(GameData::Source::demo);

    if (File {pk4Path(directory)}.exists())
        return;

    startDownload();
}

void DemoData::useFolder(const GameData::Check& check)
{
    if (!check.ok)
        return;

    stopDownload();

    GameData::saveFolder(check);
    chosenArguments = GameData::startupArguments();
    usingDemo = false;
    problem.clear();
    current = Stage::ready;
    GameData::setSource(GameData::Source::saved);

    Sys_Printf("Using Doom 3 in %s instead of the demo\n", check.root.c_str());
}

void DemoData::stopDownload()
{
    cancelled = true;

    if (unpacker.joinable())
        unpacker.join();

    // Abandons the transfer: what it had on disk stays for the next time the
    // demo is wanted.
    installer.reset();

#ifdef __EMSCRIPTEN__
    if (webStream != nullptr)
    {
        activeWebStream = nullptr;
        dhewm3_demo_fetch_abort();
        webStream->discard();
        webStream.reset();
    }
#endif

    cancelled = false;
}

DemoData::~DemoData()
{
    // A quit mid-unpack. The .part it leaves is overwritten by the next start,
    // which finds the installer still on disk and unpacks it again.
    cancelled = true;

    if (unpacker.joinable())
        unpacker.join();

#ifdef __EMSCRIPTEN__
    if (webStream != nullptr)
    {
        activeWebStream = nullptr;
        dhewm3_demo_fetch_abort();
        webStream->discard();
    }
#endif
}

void DemoData::update()
{
    if (current != Stage::unpacking || !unpackFinished)
        return;

    unpacker.join();

    // Deleted however the unpack went. After one that worked it is 485 MB of
    // nothing, and after one that did not it is most likely a bad download,
    // which only a new one fixes.
    installer->remove();

    if (!unpackError.empty())
    {
        fail(unpackError);
        return;
    }

    Sys_Printf("Unpacked the Doom 3 demo to %s\n", pk4Path(directory).c_str());
    current = Stage::ready;
}

std::int64_t DemoData::bytesDone() const
{
#ifdef __EMSCRIPTEN__
    if (current == Stage::downloading && webStream != nullptr)
        return webStream->received;
#endif

    if (current == Stage::unpacking)
        return unpackedBytes;

    if (current == Stage::downloading && installer != nullptr)
        return installer->progress().bytesReceived;

    return 0;
}

std::int64_t DemoData::bytesTotal() const
{
#ifdef __EMSCRIPTEN__
    // Known, whatever the server or a proxy in front of it says.
    if (current == Stage::downloading)
        return payloadOffset + payloadSize;
#endif

    if (current == Stage::unpacking)
        return payloadSize;

    if (current == Stage::downloading && installer != nullptr)
        return installer->progress().totalBytes;

    return -1;
}

void DemoData::retry()
{
    if (current == Stage::failed)
        startDownload();
}

std::vector<std::string> DemoData::engineArguments() const
{
    if (!usingDemo)
        return chosenArguments;

#ifndef __EMSCRIPTEN__
    // The base path too, or the engine's own default (Sys_GetPath(PATH_BASE):
    // beside the app, then the registry and Steam on Windows) would put a
    // retail install's base/ in front of the demo. The file system skips the
    // same directory added twice; a +set fs_basepath on the command line comes
    // later and still wins.
    return {"+set", "fs_basepath", directory.str(), "+set", "fs_cdpath", directory.str()};
#else
    return {"+set", "fs_cdpath", directory.str()};
#endif
}

void DemoData::startDownload()
{
    Sys_Printf("No game data found - downloading the Doom 3 demo to %s\n",
               directory.c_str());

    current = Stage::downloading;
    problem.clear();

#ifdef __EMSCRIPTEN__
    {
        auto error = std::error_code {};
        std::filesystem::create_directories(toStdPath(pk4Path(directory)).parent_path(), error);

        webStream = std::make_unique<DemoWebStream>(*this, toStdPath(pk4Path(directory)));

        char* resolved = dhewm3_demo_resolve_url(DHEWM3_WEB_DEMO_URL, installerUrl);
        webStream->url = resolved != nullptr ? resolved : installerUrl;
        free(resolved);

        Sys_Printf("Streaming the Doom 3 demo installer from %s\n", webStream->url.c_str());

        activeWebStream = webStream.get();
        dhewm3_demo_fetch_start(webStream->url.c_str());
    }
    return;
#endif

    if (installer == nullptr)
    {
        auto info = OnlineResource::Info {};
        info.name = "the Doom 3 demo";
        info.url = installerUrl;
        info.version = installerVersion;

        // Trusted once it is on disk: the only copy there ever is is one an
        // unpack is about to delete, and asking the server about it would be a
        // round trip to learn nothing.
        installer = std::make_unique<OnlineResource>(
            std::move(info), directory, OnlineResource::Freshness::trust);
    }

    // Destroying the installer abandons this, so it never calls into a DemoData
    // that has gone.
    installer->start().then(
        [this](OnlineResource::Result result)
        {
            if (result.ok)
                startUnpacking(result.path);
            else if (result.cancelled)
                fail("The download was cancelled.");
            else
                fail("The download failed: " + result.error);
        });
}

void DemoData::startUnpacking(const FilePath& installerPath)
{
    current = Stage::unpacking;
    unpackedBytes = 0;
    unpackFinished = false;
    unpackError.clear();

    unpacker = std::thread {
        [this, installerPath]
        {
            unpackError =
                unpack(installerPath, pk4Path(directory), unpackedBytes, cancelled);
            unpackFinished = true;
        }};
}

void DemoData::fail(const std::string& reason)
{
    Sys_Printf("The Doom 3 demo could not be fetched: %s\n", reason.c_str());

    current = Stage::failed;
    problem = reason;
}
} // namespace dhewm3
