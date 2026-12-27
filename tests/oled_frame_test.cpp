#include <cassert>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <utility>
#include "oled_frame.h"
#include "oled_orientation.h"
#include "oled_power.h"
#include "qrcodegen.h"

struct test_lcd_panel {
    unsigned calls = 0;
    bool x = false;
    bool y = false;
    esp_err_t result = ESP_OK;
};

esp_err_t esp_lcd_panel_mirror(esp_lcd_panel_handle_t panel, bool mirror_x, bool mirror_y)
{
    ++panel->calls;
    panel->x = mirror_x;
    panel->y = mirror_y;
    return panel->result;
}

void check_orientation()
{
    using oled::Controller;
    for (const auto controller : {Controller::sh1106, Controller::ssd1306}) {
        for (const bool rotate : {false, true}) {
            test_lcd_panel panel;
            if (oled::configure_orientation(&panel, controller, rotate) != ESP_OK) std::abort();
            const bool called = controller == Controller::ssd1306 || rotate;
            const bool mirrored = (controller == Controller::ssd1306) != rotate;
            if (panel.calls != static_cast<unsigned>(called) ||
                (called && (panel.x != mirrored || panel.y != mirrored))) std::abort();
            if (called) {
                panel.result = ESP_FAIL;
                if (oled::configure_orientation(&panel, controller, rotate) != ESP_FAIL) std::abort();
            }
        }
    }
}

bool white(const oled::Frame &frame, int x, int y)
{
    return (frame.pixels[x + (y / 8) * oled::Frame::width] & (1U << (y % 8))) != 0;
}

void check_qr(const char *payload, int expected_size, int scale)
{
    uint8_t buffer[qrcodegen_BUFFER_LEN_FOR_VERSION(2)]{};
    uint8_t code[qrcodegen_BUFFER_LEN_FOR_VERSION(2)]{};
    assert(qrcodegen_encodeText(payload, buffer, code, qrcodegen_Ecc_LOW, 1, 2,
                               qrcodegen_Mask_AUTO, true));
    const int size = qrcodegen_getSize(code);
    assert(size == expected_size);
    oled::Frame frame;
    assert(frame.qr(size, [&](int x, int y) { return qrcodegen_getModule(code, x, y); }));
    const int side = (size + 8) * scale;
    assert(side <= 64);
    const int top = (64 - side) / 2;
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            const int mx = x / scale - 4;
            const int my = y / scale - 4;
            const bool module = mx >= 0 && mx < size && my >= 0 && my < size;
            const bool expected = !module || !qrcodegen_getModule(code, mx, my);
            assert(white(frame, x, top + y) == expected);
        }
    }
    const auto qr_frame = frame;
    frame.text(64, 12, "CODE");
    frame.text(64, 24, "12345678");
    frame.text(64, 34, "901");
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < side; ++x) {
            assert(white(frame, x, y) == white(qr_frame, x, y));
        }
    }
    assert(frame.pixels != qr_frame.pixels);
}

void check_status_spacing()
{
    oled::Frame frame;
    frame.status_lines({"A", "A", "A", "A", "A", "A"});
    oled::Frame glyph;
    glyph.text(0, 0, "A");
    for (int line = 0; line < 6; ++line) {
        for (int row = 0; row < 7; ++row) {
            for (int x = 0; x < oled::Frame::width; ++x) {
                assert(white(frame, x, line * 11 + row) == white(glyph, x, row));
            }
        }
        for (int y = line * 11 + 7; y < (line + 1) * 11 && y < oled::Frame::height; ++y) {
            for (int x = 0; x < oled::Frame::width; ++x) assert(!white(frame, x, y));
        }
    }
}

int main()
{
    check_orientation();
    assert(std::strcmp(oled::version_line("1.2.3", 0).data(), "JANUS BRIDGE v1.2.3") == 0);
    assert(std::strcmp(oled::version_line("12345678", 0).data(), "JANUS BRIDGE v1234567") == 0);
    assert(std::strcmp(oled::version_line("12345678", 1000000).data(), "JANUS BRIDGE v2345678") == 0);
    assert(std::strcmp(oled::version_line("12345678", 2000000).data(), "JANUS BRIDGE v1234567") == 0);
    oled::Frame version_glyphs;
    version_glyphs.text(0, 0, "+_");
    assert(white(version_glyphs, 2, 2));
    assert(white(version_glyphs, 6, 6));
    oled::Frame lower_v, upper_v;
    lower_v.text(0, 0, "v");
    upper_v.text(0, 0, "V");
    assert(lower_v.pixels != upper_v.pixels);
    oled::Power power;
    constexpr int64_t second = 1000000;
    assert(power.update(0, false, false, 300, false));
    assert(power.update(1000 * second, false, false, 300, false));
    assert(power.update(1001 * second, true, false, 300, false));
    assert(power.update(1301 * second - 1, true, false, 300, false));
    assert(!power.update(1301 * second, true, false, 300, false));
    assert(power.update(1302 * second, true, false, 300, true));
    assert(!power.update(1602 * second, true, false, 300, false));
    assert(power.update(1603 * second, true, true, 300, false));
    assert(power.update(1723 * second, true, true, 300, false));
    assert(power.update(2023 * second - 1, true, false, 300, false));
    assert(!power.update(2023 * second, true, false, 300, false));
    assert(power.update(2024 * second, true, false, 0, false));
    assert(power.update(3000 * second, true, false, 0, false));
    assert(power.update(3001 * second, true, false, 300, false));
    assert(power.update(3301 * second, false, false, 300, false));
    assert(power.update(3302 * second, true, false, 300, false));
    assert(!power.update(3602 * second, true, false, 300, false));

    check_qr("MT:0000000000000000000", 21, 2);
    check_qr("MT:000000000000000000000000000000", 25, 1);
    check_status_spacing();
    for (const auto &sample : std::array<std::pair<uint64_t, const char *>, 10>{{
             {0, "Uptime: 0000:00:00:00"}, {59, "Uptime: 0000:00:00:59"},
             {60, "Uptime: 0000:00:01:00"}, {3599, "Uptime: 0000:00:59:59"},
             {3600, "Uptime: 0000:01:00:00"}, {86399, "Uptime: 0000:23:59:59"},
             {86400, "Uptime: 0001:00:00:00"}, {360000, "Uptime: 0004:04:00:00"},
             {9999ULL * 86400 + 86399, "Uptime: 9999:23:59:59"},
             {10000ULL * 86400, "Uptime: 10000:00:00:00"}
         }}) {
        const auto uptime = oled::uptime_line(sample.first * 1000000 + 999999);
        assert(std::strcmp(uptime.data(), sample.second) == 0);
        if (sample.first < 10000ULL * 86400) {
            assert(std::strlen(uptime.data()) == 21);
        }
    }
    const auto longest_uptime = oled::uptime_line(std::numeric_limits<uint64_t>::max());
    assert(std::strlen(longest_uptime.data()) == 26);
    oled::Frame frame;
    std::array<const char *, 6> lines{
        "JANUS BRIDGE", "WI-FI: CONNECTED", "192.168.100.123",
        "MATTER: COMMISSIONED", "DEVICES: 30/30", ""
    };
    frame.status_lines(lines);
    const auto status = frame.pixels;
    const auto zero_uptime = oled::uptime_line(0);
    lines[5] = zero_uptime.data();
    frame.status_lines(lines);
    assert(frame.pixels != status);
    const auto zero = frame;
    frame.pixels = status;
    lines[5] = "UPTIME: 0000:00:00:00";
    frame.status_lines(lines);
    assert(frame.pixels == zero.pixels);
    frame.pixels = status;
    const auto elapsed_uptime = oled::uptime_line(1000000);
    lines[5] = elapsed_uptime.data();
    frame.status_lines(lines);
    const auto elapsed = frame;
    frame.pixels = status;
    lines[5] = "UPTIME: 0000:00:00:01";
    frame.status_lines(lines);
    assert(frame.pixels == elapsed.pixels);
    frame.pixels = status;
    lines[5] = longest_uptime.data();
    frame.status_lines(lines);
    assert(frame.pixels != elapsed.pixels);
    assert(frame.pixels != zero.pixels);
    char visible_uptime[22]{};
    std::strncpy(visible_uptime, longest_uptime.data(), 21);
    oled::Frame clipped{status};
    clipped.text(0, 55, visible_uptime);
    assert(frame.pixels == clipped.pixels);
    const oled::Frame previous_status{status};
    for (int y = 0; y < 55; ++y) {
        for (int x = 0; x < oled::Frame::width; ++x) {
            assert(white(frame, x, y) == white(previous_status, x, y));
        }
    }
    for (int y = 62; y < oled::Frame::height; ++y) {
        for (int x = 0; x < oled::Frame::width; ++x) assert(!white(frame, x, y));
    }
    frame = {};
    frame.text(64, 0, "MATTER");
    assert(frame.pixels != status);
    const auto before = frame.pixels;
    assert(!frame.qr(29, [](int, int) { return true; }));
    assert(frame.pixels == before);
}
