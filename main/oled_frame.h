#pragma once

#include <array>
#include <cinttypes>
#include <cstdio>
#include <cstdint>
#include <cstring>

namespace oled {

inline std::array<char, 22> version_line(const char *version, uint64_t uptime_us)
{
    constexpr size_t visible_version_chars = 7;
    const size_t length = std::strlen(version);
    const size_t offset = length > visible_version_chars
        ? (uptime_us / 1000000) % (length - visible_version_chars + 1)
        : 0;
    std::array<char, 22> line{};
    std::snprintf(line.data(), line.size(), "JANUS BRIDGE v%.*s",
                  static_cast<int>(visible_version_chars), version + offset);
    return line;
}

inline std::array<char, 32> uptime_line(uint64_t uptime_us)
{
    const uint64_t seconds = uptime_us / 1000000;
    std::array<char, 32> line{};
    std::snprintf(line.data(), line.size(), "Uptime: %04" PRIu64 ":%02u:%02u:%02u",
                  seconds / 86400, static_cast<unsigned>((seconds / 3600) % 24),
                  static_cast<unsigned>((seconds / 60) % 60),
                  static_cast<unsigned>(seconds % 60));
    return line;
}

class Frame {
public:
    static constexpr int width = 128;
    static constexpr int height = 64;
    std::array<uint8_t, width * height / 8> pixels{};

    void pixel(int x, int y, bool white)
    {
        if (x < 0 || x >= width || y < 0 || y >= height) return;
        auto &byte = pixels[x + (y / 8) * width];
        const uint8_t mask = 1U << (y % 8);
        if (white) byte |= mask;
        else byte &= ~mask;
    }

    void text(int x, int y, const char *value)
    {
        for (; *value && x + 5 <= width; ++value, x += 6) {
            const char ch = *value >= 'a' && *value <= 'z' ? *value - 'a' + 'A' : *value;
            const uint8_t *glyph = nullptr;
            if (ch >= '0' && ch <= '9') glyph = digits[ch - '0'];
            else if (ch >= 'A' && ch <= 'Z') glyph = letters[ch - 'A'];
            if (*value == 'v') glyph = lower_v;
            for (int column = 0; column < 5; ++column) {
                uint8_t bits = glyph ? glyph[column] : 0;
                if (*value == '.') bits = column == 2 ? 0x40 : 0;
                if (*value == ':') bits = column == 2 ? 0x14 : 0;
                if (*value == '/') bits = 1U << (5 - column);
                if (*value == '-') bits = 0x08;
                if (*value == '+') bits = column == 2 ? 0x1c : 0x08;
                if (*value == '_') bits = 0x40;
                for (int row = 0; row < 7; ++row) {
                    pixel(x + column, y + row, bits & (1U << row));
                }
            }
        }
    }

    void status_lines(const std::array<const char *, 6> &lines)
    {
        int y = 0;
        for (const char *line : lines) {
            text(0, y, line);
            y += 11;
        }
    }

    template <typename Module>
    bool qr(int size, Module module)
    {
        constexpr int quiet = 4;
        if (size < 21 || size > 25) return false;
        const int scale = height / (size + quiet * 2);
        const int side = (size + quiet * 2) * scale;
        const int top = (height - side) / 2;
        for (int y = 0; y < side; ++y) {
            for (int x = 0; x < side; ++x) {
                const int mx = x / scale - quiet;
                const int my = y / scale - quiet;
                const bool black = mx >= 0 && mx < size && my >= 0 && my < size &&
                                   module(mx, my);
                pixel(x, top + y, !black);
            }
        }
        return true;
    }

private:
    inline static constexpr uint8_t lower_v[5] = {0x1c, 0x20, 0x40, 0x20, 0x1c};
    inline static constexpr uint8_t digits[10][5] = {
        {0x3e,0x51,0x49,0x45,0x3e}, {0x00,0x42,0x7f,0x40,0x00},
        {0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4b,0x31},
        {0x18,0x14,0x12,0x7f,0x10}, {0x27,0x45,0x45,0x45,0x39},
        {0x3c,0x4a,0x49,0x49,0x30}, {0x01,0x71,0x09,0x05,0x03},
        {0x36,0x49,0x49,0x49,0x36}, {0x06,0x49,0x49,0x29,0x1e},
    };
    inline static constexpr uint8_t letters[26][5] = {
        {0x7e,0x11,0x11,0x11,0x7e}, {0x7f,0x49,0x49,0x49,0x36},
        {0x3e,0x41,0x41,0x41,0x22}, {0x7f,0x41,0x41,0x22,0x1c},
        {0x7f,0x49,0x49,0x49,0x41}, {0x7f,0x09,0x09,0x09,0x01},
        {0x3e,0x41,0x49,0x49,0x7a}, {0x7f,0x08,0x08,0x08,0x7f},
        {0x00,0x41,0x7f,0x41,0x00}, {0x20,0x40,0x41,0x3f,0x01},
        {0x7f,0x08,0x14,0x22,0x41}, {0x7f,0x40,0x40,0x40,0x40},
        {0x7f,0x02,0x0c,0x02,0x7f}, {0x7f,0x04,0x08,0x10,0x7f},
        {0x3e,0x41,0x41,0x41,0x3e}, {0x7f,0x09,0x09,0x09,0x06},
        {0x3e,0x41,0x51,0x21,0x5e}, {0x7f,0x09,0x19,0x29,0x46},
        {0x46,0x49,0x49,0x49,0x31}, {0x01,0x01,0x7f,0x01,0x01},
        {0x3f,0x40,0x40,0x40,0x3f}, {0x1f,0x20,0x40,0x20,0x1f},
        {0x3f,0x40,0x38,0x40,0x3f}, {0x63,0x14,0x08,0x14,0x63},
        {0x07,0x08,0x70,0x08,0x07}, {0x61,0x51,0x49,0x45,0x43},
    };
};

} // namespace oled
