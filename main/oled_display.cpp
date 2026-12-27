#include "oled_display.h"
#include "oled_frame.h"
#include "oled_orientation.h"
#include "oled_power.h"
#include "oled_settings.h"
#include "tuya_bridge.h"
#include "matter_service.h"
#include "web_auth.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <driver/i2c_master.h>
#include <esp_app_desc.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_sh1106.h>
#include <esp_lcd_panel_ssd1306.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <qrcode.h>

namespace {

constexpr char kTag[] = "bridge-oled";

#if CONFIG_BRIDGE_OLED_ENABLE
i2c_master_bus_handle_t bus = nullptr;
esp_lcd_panel_io_handle_t io = nullptr;
esp_lcd_panel_handle_t panel = nullptr;
std::atomic<bool> wake_requested{false};

void release_display()
{
    if (panel) { esp_lcd_panel_del(panel); panel = nullptr; }
    if (io) { esp_lcd_panel_io_del(io); io = nullptr; }
    if (bus) { i2c_del_master_bus(bus); bus = nullptr; }
}

esp_err_t pairing_frame(oled::Frame &frame)
{
    const auto codes = bridge::matter::get_onboarding_codes();
    if (codes.qr_error != CHIP_NO_ERROR || codes.manual_error != CHIP_NO_ERROR) return ESP_FAIL;
    frame = {};
    bool rendered = false;
    // The encoder calls this callback synchronously while its QR buffer is valid.
    struct Context { oled::Frame &frame; bool &rendered; } context{frame, rendered};
    esp_qrcode_config_t config = ESP_QRCODE_CONFIG_DEFAULT();
    config.max_qrcode_version = 2;
    config.user_data = &context;
    config.display_func_with_cb = [](esp_qrcode_handle_t code, void *data) {
        auto &ctx = *static_cast<Context *>(data);
        ctx.rendered = ctx.frame.qr(esp_qrcode_get_size(code), [code](int x, int y) {
            return esp_qrcode_get_module(code, x, y);
        });
    };
    // The encoder logs the pairing payload at INFO; keep credentials off diagnostics.
    esp_log_level_set("QRCODE", ESP_LOG_WARN);
    esp_err_t err = esp_qrcode_generate(&config, codes.qr);
    if (err != ESP_OK || !rendered) {
        ESP_LOGE(kTag, "Unable to render onboarding QR: %s", esp_err_to_name(err));
        return err != ESP_OK ? err : ESP_ERR_INVALID_SIZE;
    }
    frame.text(64, 0, "MATTER");
    frame.text(64, 12, "CODE");
    const size_t length = std::strlen(codes.manual);
    for (size_t offset = 0; offset < length; offset += 8) {
        char line[9] = {};
        std::strncpy(line, codes.manual + offset, 8);
        frame.text(64, 24 + static_cast<int>(offset / 8) * 10, line);
    }
    return ESP_OK;
}

void display_task(void *)
{
    oled::Frame pairing;
    oled::Frame sent;
    bool pairing_ready = false;
    bool first = true;
    bool display_on = true;
    oled::Power power;
    uint32_t retry = 0;
    while (true) {
        const auto status = bridge::matter::get_status();
        char setup_code[9] = {};
        const bool setup_active = bridge::web_auth::setup_code(setup_code);
        uint32_t timeout_seconds = 0;
        // A settings failure keeps recovery and pairing visible.
        (void)oled::get_timeout(timeout_seconds);
        const bool should_display = power.update(esp_timer_get_time(), status.fabric_count != 0,
                                                  setup_active, timeout_seconds,
                                                  wake_requested.exchange(false));
        if (!should_display) {
            if (display_on) {
                esp_err_t err = esp_lcd_panel_disp_on_off(panel, false);
                if (err != ESP_OK) {
                    ESP_LOGE(kTag, "OLED power off failed: %s", esp_err_to_name(err));
                    break;
                }
                display_on = false;
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        oled::Frame frame;
        if (setup_active) {
            frame.status_lines({"WEB ACCOUNT", "ENTER CODE:", setup_code,
                                "OPEN /recovery", "CODE VALID 2 MIN", ""});
        } else if (status.fabric_count == 0) {
            if (!pairing_ready && retry == 0) {
                pairing_ready = pairing_frame(pairing) == ESP_OK;
                if (!pairing_ready) retry = 30;
            }
            if (retry > 0) --retry;
            if (pairing_ready) frame = pairing;
            else frame.text(0, 24, "MATTER CODE ERROR");
            frame.text(64, 54, status.window_open ? "OPEN" : "CLOSED");
        } else {
            wifi_ap_record_t ap{};
            const bool wifi = esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
            esp_netif_ip_info_t ip{};
            esp_netif_t *station = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
            char address[16] = {};
            if (wifi && station && esp_netif_get_ip_info(station, &ip) == ESP_OK && ip.ip.addr != 0) {
                esp_ip4addr_ntoa(&ip.ip, address, sizeof(address));
            }
            unsigned connected = 0;
            for (uint16_t i = 0; i < TUYA_DEVICE_COUNT; ++i) {
                if (tuya_bridge_is_reachable(i)) ++connected;
            }
            char count[24];
            std::snprintf(count, sizeof(count), "DEVICES: %u/%u", connected, tuya_bridge_device_count());
            const auto uptime_us = esp_timer_get_time();
            const auto title = oled::version_line(esp_app_get_description()->version, uptime_us);
            const auto uptime = oled::uptime_line(uptime_us);
            frame.status_lines({
                title.data(),
                wifi ? "WI-FI: CONNECTED" : "WI-FI: DISCONNECTED",
                address[0] ? address : "IP: NO ADDRESS",
                "MATTER: COMMISSIONED",
                count,
                uptime.data()
            });
        }
        if (first || frame.pixels != sent.pixels) {
            esp_err_t err = esp_lcd_panel_draw_bitmap(panel, 0, 0, oled::Frame::width,
                                                     oled::Frame::height, frame.pixels.data());
            if (err != ESP_OK) {
                ESP_LOGE(kTag, "OLED update failed; stopping display: %s", esp_err_to_name(err));
                break;
            }
            sent = frame;
            first = false;
        }
        if (!display_on) {
            esp_err_t err = esp_lcd_panel_disp_on_off(panel, true);
            if (err != ESP_OK) {
                ESP_LOGE(kTag, "OLED power on failed: %s", esp_err_to_name(err));
                break;
            }
            display_on = true;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    release_display();
    vTaskDelete(nullptr);
}

esp_err_t initialize_display()
{
    i2c_master_bus_config_t bus_config{};
    bus_config.i2c_port = I2C_NUM_0;
    bus_config.sda_io_num = static_cast<gpio_num_t>(CONFIG_BRIDGE_OLED_SDA);
    bus_config.scl_io_num = static_cast<gpio_num_t>(CONFIG_BRIDGE_OLED_SCL);
    bus_config.clk_source = I2C_CLK_SRC_DEFAULT;
    bus_config.glitch_ignore_cnt = 7;
    bus_config.flags.enable_internal_pullup = true;
    esp_err_t err = i2c_new_master_bus(&bus_config, &bus);
    if (err != ESP_OK) return err;

    uint8_t address = 0x3c;
    err = i2c_master_probe(bus, address, 100);
    if (err == ESP_ERR_NOT_FOUND) {
        address = 0x3d;
        err = i2c_master_probe(bus, address, 100);
    }
    if (err != ESP_OK) return err;

    esp_lcd_panel_io_i2c_config_t io_config{};
    io_config.dev_addr = address;
    io_config.scl_speed_hz = 400000;
    io_config.control_phase_bytes = 1;
    io_config.lcd_cmd_bits = 8;
    io_config.lcd_param_bits = 8;
    io_config.dc_bit_offset = 6;
    err = esp_lcd_new_panel_io_i2c(bus, &io_config, &io);
    if (err != ESP_OK) return err;
    esp_lcd_panel_dev_config_t panel_config{};
    panel_config.bits_per_pixel = 1;
    panel_config.reset_gpio_num = -1;
#if CONFIG_BRIDGE_OLED_CONTROLLER_SSD1306
    esp_lcd_panel_ssd1306_config_t ssd1306_config{};
    ssd1306_config.height = oled::Frame::height;
    panel_config.vendor_config = &ssd1306_config;
    err = esp_lcd_new_panel_ssd1306(io, &panel_config, &panel);
    constexpr char controller[] = "SSD1306";
    constexpr auto controller_type = oled::Controller::ssd1306;
#else
    esp_lcd_panel_sh1106_config_t sh1106_config{};
    sh1106_config.height = oled::Frame::height;
    panel_config.vendor_config = &sh1106_config;
    err = esp_lcd_new_panel_sh1106(io, &panel_config, &panel);
    constexpr char controller[] = "SH1106";
    constexpr auto controller_type = oled::Controller::sh1106;
#endif
    if (err == ESP_OK) err = esp_lcd_panel_reset(panel);
    if (err == ESP_OK) err = esp_lcd_panel_init(panel);
#if CONFIG_BRIDGE_OLED_ROTATE_180
    constexpr bool rotate_180 = true;
#else
    constexpr bool rotate_180 = false;
#endif
    if (err == ESP_OK) err = oled::configure_orientation(panel, controller_type, rotate_180);
    if (err == ESP_OK) err = esp_lcd_panel_disp_on_off(panel, true);
    if (err != ESP_OK) return err;
    if (xTaskCreate(display_task, "bridge-oled", 8192, nullptr, 2, nullptr) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(kTag, "%s started: SDA=%d SCL=%d address=0x%02x rotation=%d",
             controller, CONFIG_BRIDGE_OLED_SDA, CONFIG_BRIDGE_OLED_SCL, address,
             rotate_180 ? 180 : 0);
    return ESP_OK;
}
#endif

} // namespace

esp_err_t oled_display_start()
{
#if CONFIG_BRIDGE_OLED_ENABLE
    esp_err_t err = initialize_display();
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "OLED unavailable; bridge continues without display: %s", esp_err_to_name(err));
        release_display();
    }

    return err;
#else
    ESP_LOGI(kTag, "OLED disabled in configuration");
    return ESP_OK;
#endif
}

void oled_display_wake()
{
#if CONFIG_BRIDGE_OLED_ENABLE
    wake_requested.store(true);
#endif
}
