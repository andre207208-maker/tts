#include "wav_writer.hpp"
#include <cstdio>

namespace edith {

namespace {
void write_u16_le(std::FILE* f, uint16_t v) {
    uint8_t buf[2] = {
        static_cast<uint8_t>(v & 0xFFu),
        static_cast<uint8_t>((v >> 8) & 0xFFu)
    };
    std::fwrite(buf, 1, 2, f);
}

void write_u32_le(std::FILE* f, uint32_t v) {
    uint8_t buf[4] = {
        static_cast<uint8_t>(v & 0xFFu),
        static_cast<uint8_t>((v >> 8) & 0xFFu),
        static_cast<uint8_t>((v >> 16) & 0xFFu),
        static_cast<uint8_t>((v >> 24) & 0xFFu)
    };
    std::fwrite(buf, 1, 4, f);
}
} // namespace

bool write_wav_file(const char* filepath,
                    const int16_t* samples,
                    size_t sample_count,
                    uint32_t sample_rate) {
    if (!filepath || (!samples && sample_count > 0)) {
        return false;
    }

    std::FILE* f = std::fopen(filepath, "wb");
    if (!f) {
        return false;
    }

    const uint16_t channels = 1;
    const uint16_t bits_per_sample = 16;
    const uint32_t byte_rate = sample_rate * channels * (bits_per_sample / 8u);
    const uint16_t block_align = channels * (bits_per_sample / 8u);
    const uint32_t data_bytes = static_cast<uint32_t>(sample_count * sizeof(int16_t));
    const uint32_t riff_size = 36u + data_bytes;

    // RIFF header
    std::fwrite("RIFF", 1, 4, f);
    write_u32_le(f, riff_size);
    std::fwrite("WAVE", 1, 4, f);

    // fmt subchunk (PCM = 1)
    std::fwrite("fmt ", 1, 4, f);
    write_u32_le(f, 16u);
    write_u16_le(f, 1u);
    write_u16_le(f, channels);
    write_u32_le(f, sample_rate);
    write_u32_le(f, byte_rate);
    write_u16_le(f, block_align);
    write_u16_le(f, bits_per_sample);

    // data subchunk
    std::fwrite("data", 1, 4, f);
    write_u32_le(f, data_bytes);

    // Write little-endian 16-bit PCM samples portably
    for (size_t i = 0; i < sample_count; ++i) {
        write_u16_le(f, static_cast<uint16_t>(samples[i]));
    }

    std::fclose(f);
    return true;
}

} // namespace edith
