#pragma once

#include <cstddef>
#include <cstdint>
#include <esp_err.h>

namespace bridge::led {

enum class State : uint8_t { boot, uncommissioned, window, commissioning, ota, idle, tuya, matter, web, count };
enum class Effect : uint8_t { off, solid, blink, breathe };
enum class Model : uint8_t { ws2812, sk6812 };
enum class ColorOrder : uint8_t { rgb, grb, brg };
constexpr unsigned state_count = static_cast<unsigned>(State::count);
constexpr uint32_t activity_duration_ms = 30;

struct Timing {
    uint8_t zero_high;
    uint8_t zero_low;
    uint8_t one_high;
    uint8_t one_low;
};

constexpr Timing timing(Model model)
{
    return model == Model::sk6812 ? Timing{3, 9, 7, 6} : Timing{4, 8, 8, 4};
}

inline void encode_pixels(uint8_t *pixels, std::size_t count, uint32_t color, ColorOrder order)
{
    const uint8_t red = static_cast<uint8_t>(color >> 16);
    const uint8_t green = static_cast<uint8_t>(color >> 8);
    const uint8_t blue = static_cast<uint8_t>(color);
    for (std::size_t i = 0; i < count; ++i) {
        switch (order) {
        case ColorOrder::rgb:
            pixels[i * 3] = red;
            pixels[i * 3 + 1] = green;
            pixels[i * 3 + 2] = blue;
            break;
        case ColorOrder::grb:
            pixels[i * 3] = green;
            pixels[i * 3 + 1] = red;
            pixels[i * 3 + 2] = blue;
            break;
        case ColorOrder::brg:
            pixels[i * 3] = blue;
            pixels[i * 3 + 1] = red;
            pixels[i * 3 + 2] = green;
            break;
        }
    }
}

struct Setting {
    uint32_t color;
    uint8_t brightness;
    Effect effect;
};

struct Settings {
    Setting states[state_count];
};

class Activity {
public:
    void add(uint8_t pending) { queued_ |= pending & 3; }
    void clear() { queued_ = 0; active_ = State::count; }

    State select(int64_t now_us, const Settings &settings)
    {
        if (active_ != State::count) {
            const auto &setting = settings.states[static_cast<unsigned>(active_)];
            if (now_us - started_ >= activity_duration_ms * 1000 ||
                setting.effect == Effect::off || setting.brightness == 0) active_ = State::count;
        }
        while (active_ == State::count && queued_) {
            const uint8_t bit = queued_ == 3 ? (last_ == State::tuya ? 2 : 1)
                                              : (queued_ & 1 ? 1 : 2);
            queued_ &= ~bit;
            const State next = bit == 1 ? State::tuya : State::matter;
            const auto &setting = settings.states[static_cast<unsigned>(next)];
            if (setting.effect != Effect::off && setting.brightness != 0) {
                active_ = last_ = next;
                started_ = now_us;
            }
        }
        return active_;
    }

    uint32_t elapsed_ms(int64_t now_us) const
    {
        return static_cast<uint32_t>((now_us - started_) / 1000);
    }

private:
    uint8_t queued_ = 0;
    State active_ = State::count;
    State last_ = State::matter;
    int64_t started_ = 0;
};

bool valid(const Settings &settings);
bool valid_for_save(const Settings &settings);
esp_err_t initialize_settings();
esp_err_t get_settings(Settings &settings);
uint32_t get_settings_revision();
esp_err_t set_settings(const Settings &settings);
esp_err_t start();
bool available();
void set_booting(bool value);
void set_matter_ready();
void set_updating(bool value);
void indicate_activity(State state);

inline State select_state(bool boot, bool uncommissioned, bool window, bool commissioning, bool ota,
                          bool commissioned, bool web_open)
{
    if (ota) return State::ota;
    if (boot) return State::boot;
    if (commissioning) return State::commissioning;
    if (window) return State::window;
    if (uncommissioned) return State::uncommissioned;
    if (web_open) return State::web;
    return commissioned ? State::idle : State::count;
}

inline uint8_t activity_effect_level(Effect effect, uint32_t elapsed_ms)
{
    if (elapsed_ms >= activity_duration_ms) return 0;
    switch (effect) {
    case Effect::solid: return 100;
    case Effect::blink: return elapsed_ms < activity_duration_ms / 2 ? 100 : 0;
    case Effect::breathe: {
        const uint32_t phase = elapsed_ms <= activity_duration_ms / 2
                                   ? elapsed_ms : activity_duration_ms - elapsed_ms;
        return static_cast<uint8_t>(phase * 200 / activity_duration_ms);
    }
    default: return 0;
    }
}

inline uint8_t effect_level(Effect effect, uint32_t ms)
{
    switch (effect) {
    case Effect::solid: return 100;
    case Effect::blink: return ms % 1000 < 500 ? 100 : 0;
    case Effect::breathe: {
        const uint32_t phase = ms % 2000;
        return static_cast<uint8_t>((phase <= 1000 ? phase : 2000 - phase) / 10);
    }
    default: return 0;
    }
}

} // namespace bridge::led
