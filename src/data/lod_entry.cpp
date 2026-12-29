#include "mm6r/data/lod_entry.h"

#include "mm6r/core/log.h"
#include "mm6r/data/binary_reader.h"

#include <zlib.h>

#include <cstdint>
#include <format>
#include <limits>
#include <string>

namespace mm6r::data {

using core::makeError;
using core::Result;

namespace {

constexpr std::size_t kFileHeaderSize = 48;
constexpr std::size_t kMaxSize = std::numeric_limits<uLong>::max();

// `compressed` into `out` with its checksum not looked at; true when the
// stream comes to its own end and fills `out` exactly. The GOG copy's
// Games.lod has two maps (cd3.blv, d08.blv) that are whole but for it.
bool inflateUnchecked(std::span<const std::byte> compressed, std::span<std::byte> out) {
    // zlib counts in uInt here; no entry of the game comes near that.
    if (compressed.size() > std::numeric_limits<uInt>::max() ||
        out.size() > std::numeric_limits<uInt>::max()) {
        return false;
    }
    z_stream stream{};
    std::vector<std::byte> in(compressed.begin(), compressed.end()); // zlib's pointer is not to const
    stream.next_in = reinterpret_cast<Bytef*>(in.data());
    stream.avail_in = static_cast<uInt>(in.size());
    stream.next_out = reinterpret_cast<Bytef*>(out.data());
    stream.avail_out = static_cast<uInt>(out.size());
    if (inflateInit(&stream) != Z_OK) {
        return false;
    }
    const bool whole = inflateValidate(&stream, 0) == Z_OK && ::inflate(&stream, Z_FINISH) == Z_STREAM_END &&
                       stream.avail_out == 0;
    inflateEnd(&stream);
    return whole;
}

} // namespace

Result<std::vector<std::byte>> inflate(std::span<const std::byte> compressed, std::size_t unpackedSize,
                                       std::string_view name) {
    if (compressed.size() > kMaxSize || unpackedSize > kMaxSize) {
        return makeError("compressed data too large", std::string(name));
    }
    std::vector<std::byte> out(unpackedSize);
    auto outSize = static_cast<uLongf>(unpackedSize);
    const int status =
        uncompress(reinterpret_cast<Bytef*>(out.data()), &outSize,
                   reinterpret_cast<const Bytef*>(compressed.data()), static_cast<uLong>(compressed.size()));
    if (status == Z_DATA_ERROR && inflateUnchecked(compressed, out)) {
        core::logger("data")->warn("{}: its checksum is wrong, its data is whole", name);
        return out;
    }
    if (status != Z_OK) {
        return makeError(std::format("zlib error {} ({} bytes expected)", status, unpackedSize),
                         std::string(name));
    }
    if (outSize != unpackedSize) {
        return makeError(std::format("unpacked {} bytes, expected {}", outSize, unpackedSize),
                         std::string(name));
    }
    return out;
}

Result<std::vector<std::byte>> unpackMapEntry(std::span<const std::byte> entry, std::string_view name) {
    BinaryReader reader(entry, std::string(name));
    const auto packedSize = reader.read<std::uint32_t>();
    const auto unpackedSize = reader.read<std::uint32_t>();
    if (!packedSize || !unpackedSize) {
        return makeError("truncated map entry header", std::string(name));
    }
    // A save's own maps: the size of the whole entry.
    constexpr std::uint32_t kHeader = 8;
    const std::uint32_t size = packedSize.value() == entry.size() && entry.size() >= kHeader
                                   ? packedSize.value() - kHeader
                                   : packedSize.value();
    const auto packed = reader.readBytes(size);
    if (!packed) {
        return packed.error();
    }
    return inflate(packed.value(), unpackedSize.value(), name);
}

Result<std::vector<std::byte>> unpackDataFile(std::span<const std::byte> entry, std::string_view name) {
    if (entry.size() < kFileHeaderSize) {
        return makeError("truncated file header", std::string(name));
    }
    BinaryReader reader(entry, std::string(name));
    (void)reader.seek(16);
    const std::uint32_t pixelSize = reader.read<std::uint32_t>().value();
    const std::uint32_t dataSize = reader.read<std::uint32_t>().value();
    (void)reader.seek(40);
    const std::uint32_t unpackedSize = reader.read<std::uint32_t>().value();
    (void)reader.seek(kFileHeaderSize);

    if (pixelSize != 0) {
        return makeError("entry is an image, not a file", std::string(name));
    }
    const auto data = reader.readBytes(dataSize);
    if (!data) {
        return data.error();
    }
    if (unpackedSize == 0) {
        return std::vector<std::byte>(data.value().begin(), data.value().end());
    }
    return inflate(data.value(), unpackedSize, name);
}

} // namespace mm6r::data
