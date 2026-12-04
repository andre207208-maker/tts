#ifndef WAV_WRITER_HPP
#define WAV_WRITER_HPP

#include <cstddef>
#include <cstdint>

namespace edith {

// Desktop / Termux prototype utility for saving 16-bit mono PCM WAV files.
// Isolated from the DSP core so ESP32 firmware can replace it with I2S output.
bool write_wav_file(const char* filepath,
                    const int16_t* samples,
                    size_t sample_count,
                    uint32_t sample_rate = 22050);

} // namespace edith

#endif // WAV_WRITER_HPP
