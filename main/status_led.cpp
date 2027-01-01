#include "status_led.h"
#include "matter_service.h"
#include "web_auth.h"
#include "sdkconfig.h"

#include <atomic>
#include <driver/rmt_tx.h>
#include <driver/rmt_encoder.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace bridge::led {
namespace {
constexpr char kTag[] = "status-led";
std::atomic<bool> booting{true};
std::atomic<bool> matter_ready{false};
std::atomic<bool> updating{false};
std::atomic<bool> running{false};
std::atomic<uint8_t> pending_activity{0};
rmt_channel_handle_t channel = nullptr;
rmt_encoder_handle_t encoder = nullptr;
uint8_t pixels[CONFIG_BRIDGE_LED_COUNT * 3]{};
#if CONFIG_BRIDGE_LED_COLOR_ORDER_RGB
constexpr ColorOrder color_order = ColorOrder::rgb;
#elif CONFIG_BRIDGE_LED_COLOR_ORDER_GRB
constexpr ColorOrder color_order = ColorOrder::grb;
#elif CONFIG_BRIDGE_LED_COLOR_ORDER_BRG
constexpr ColorOrder color_order = ColorOrder::brg;
#else
#error "A supported status LED color order must be configured"
#endif

void led_task(void *)
{
    uint32_t previous = 0xffffffff;
    Activity activity;
    int64_t next_status_poll = 0;
    bool uncommissioned = false, window = false, commissioning = false, commissioned = false;
    Settings settings{};
    bool settings_loaded = false;
    uint32_t settings_seen = UINT32_MAX;
    while (true) {
        const int64_t now = esp_timer_get_time();
        if (matter_ready.load() && !booting.load() && !updating.load() &&
            now >= next_status_poll) {
            const auto status = bridge::matter::get_status();
            uncommissioned = status.fabric_count == 0;
            commissioned = !uncommissioned;
            window = status.window_open;
            commissioning = status.commissioning_active;
            next_status_poll = now + 200000;
        }
        const uint32_t settings_revision = get_settings_revision();
        if (settings_revision != settings_seen) {
            settings_loaded = get_settings(settings) == ESP_OK;
            settings_seen = settings_revision;
        }
        State state = select_state(booting.load(), uncommissioned, window,
                                   commissioning, updating.load(), commissioned,
                                   web_auth::page_open());
        uint32_t color = 0;
        if (state != State::idle || !settings_loaded) {
            pending_activity.exchange(0);
            activity.clear();
        } else {
            activity.add(pending_activity.exchange(0));
            const State selected = activity.select(now, settings);
            if (selected != State::count) state = selected;
        }
        if (state != State::count && settings_loaded) {
            const auto &s = settings.states[static_cast<unsigned>(state)];
            const uint32_t effect = state == State::tuya || state == State::matter
                                        ? activity_effect_level(s.effect, activity.elapsed_ms(now))
                                        : effect_level(s.effect, now / 1000);
            const uint32_t level = s.brightness * effect;
            const uint32_t red = ((s.color >> 16) & 255) * level / 10000;
            const uint32_t green = ((s.color >> 8) & 255) * level / 10000;
            const uint32_t blue = (s.color & 255) * level / 10000;
            color = (red << 16) | (green << 8) | blue;
        }
        if (color != previous) {
            encode_pixels(pixels, CONFIG_BRIDGE_LED_COUNT, color, color_order);
            rmt_transmit_config_t tx{};
            esp_err_t err = rmt_transmit(channel, encoder, pixels, sizeof(pixels), &tx);
            if (err == ESP_OK) err = rmt_tx_wait_all_done(channel, 1000);
            if (err != ESP_OK) {
                ESP_LOGE(kTag, "LED update failed: %s", esp_err_to_name(err));
                running.store(false);
                const esp_err_t disable_err = rmt_disable(channel);
                if (disable_err != ESP_OK) {
                    ESP_LOGE(kTag, "Unable to stop LED channel: %s", esp_err_to_name(disable_err));
                }
                vTaskDelete(nullptr);
                return;
            }
            previous = color;
        }
        vTaskDelay(pdMS_TO_TICKS(10) ? pdMS_TO_TICKS(10) : 1);
    }
}
}

esp_err_t start()
{
    rmt_tx_channel_config_t config{};
    config.gpio_num = static_cast<gpio_num_t>(CONFIG_BRIDGE_LED_GPIO);
    config.clk_src = RMT_CLK_SRC_DEFAULT;
    config.resolution_hz = 10000000;
    config.mem_block_symbols = 64;
    config.trans_queue_depth = 1;
    esp_err_t err = rmt_new_tx_channel(&config, &channel);
    if (err == ESP_OK) {
        rmt_bytes_encoder_config_t bytes{};
#if CONFIG_BRIDGE_LED_TYPE_WS2812
        constexpr Timing signal = timing(Model::ws2812);
#elif CONFIG_BRIDGE_LED_TYPE_SK6812
        constexpr Timing signal = timing(Model::sk6812);
#else
#error "A supported status LED type must be configured"
#endif
        bytes.bit0.level0 = 1;
        bytes.bit0.duration0 = signal.zero_high;
        bytes.bit0.level1 = 0;
        bytes.bit0.duration1 = signal.zero_low;
        bytes.bit1.level0 = 1;
        bytes.bit1.duration0 = signal.one_high;
        bytes.bit1.level1 = 0;
        bytes.bit1.duration1 = signal.one_low;
        bytes.flags.msb_first = 1;
        err = rmt_new_bytes_encoder(&bytes, &encoder);
    }
    if (err == ESP_OK) err = rmt_enable(channel);
    if (err == ESP_OK) {
        running.store(true);
        if (xTaskCreate(led_task, "status-led", 4096, nullptr, 3, nullptr) != pdPASS) {
            running.store(false);
            rmt_disable(channel);
            err = ESP_ERR_NO_MEM;
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Unable to initialize LED: %s", esp_err_to_name(err));
        if (encoder) rmt_del_encoder(encoder);
        if (channel) rmt_del_channel(channel);
        encoder = nullptr;
        channel = nullptr;
    }
    return err;
}

bool available() { return running.load(); }
void set_booting(bool value) { booting.store(value); }
void set_matter_ready() { matter_ready.store(true); }
void set_updating(bool value) { updating.store(value); }
void indicate_activity(State state)
{
    if (!running.load()) return;
    if (state == State::tuya) pending_activity.fetch_or(1);
    else if (state == State::matter) pending_activity.fetch_or(2);
}
} // namespace bridge::led
