#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>

namespace mm6r::test {

inline void putNumber(std::ofstream& out, std::uint32_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) {
        out.put(static_cast<char>((value >> (8 * i)) & 0xFFU));
    }
}

// A tenth of a second of silence as a WAV file.
inline void writeWave(const std::filesystem::path& file) {
    constexpr std::uint32_t kSamples = 2205;
    std::ofstream out(file, std::ios::binary);
    out.write("RIFF", 4);
    putNumber(out, 36 + (kSamples * 2), 4);
    out.write("WAVEfmt ", 8);
    putNumber(out, 16, 4);
    putNumber(out, 1, 2);
    putNumber(out, 1, 2);
    putNumber(out, 22050, 4);
    putNumber(out, 22050 * 2, 4);
    putNumber(out, 2, 2);
    putNumber(out, 16, 2);
    out.write("data", 4);
    putNumber(out, kSamples * 2, 4);
    for (std::uint32_t i = 0; i < kSamples * 2; ++i) {
        out.put('\0');
    }
}

} // namespace mm6r::test
