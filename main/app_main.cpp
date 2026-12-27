#include <esp_err.h>
#include <esp_log.h>
#include <nvs_flash.h>
#include <nvs.h>
#include <esp_event.h>
#include <esp_netif.h>
#include <mdns.h>
#include <esp_timer.h>
#include <driver/gpio.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <esp_matter.h>
#include <esp_matter_console.h>
#include "tuya_bridge.h"
#include "web_server.h"
#include "oled_display.h"
#include "oled_settings.h"
#include "boot_button.h"
#include "bridge_reset.h"
#include "matter_service.h"
#include "web_auth.h"
#include "ota_update.h"
#include "status_led.h"

#include <app/clusters/on-off-server/on-off-server.h>

using namespace esp_matter;
using namespace esp_matter::attribute;
using namespace esp_matter::endpoint;
using namespace chip::app::Clusters;

static const char *TAG = "tuya-matter";
static bool s_web_mdns_started = false;

static void erase_bridge_nvs(void)
{
    esp_err_t err = nvs_flash_erase();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to erase main NVS partition: %s",
                 esp_err_to_name(err));
    } else {
        ESP_LOGW(TAG, "Main NVS partition erased");
    }

    err = nvs_flash_erase_partition("fctry");
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to erase factory partition: %s",
                 esp_err_to_name(err));
    } else {
        ESP_LOGW(TAG, "Factory partition erased");
    }

    err = nvs_flash_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to reinitialize main NVS: %s",
                 esp_err_to_name(err));
    }
}

void bridge_factory_reset()
{
    erase_bridge_nvs();
    const esp_err_t err = esp_matter::factory_reset();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Factory reset reported an error: %s", esp_err_to_name(err));
    }
}

static void boot_button_task(void *arg)
{
    (void)arg;

    constexpr gpio_num_t kBootButtonGpio = GPIO_NUM_0;

    gpio_config_t config = {};
    config.pin_bit_mask = 1ULL << kBootButtonGpio;
    config.mode = GPIO_MODE_INPUT;
    config.pull_up_en = GPIO_PULLUP_ENABLE;
    config.pull_down_en = GPIO_PULLDOWN_DISABLE;
    config.intr_type = GPIO_INTR_DISABLE;
    esp_err_t err = gpio_config(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to configure BOOT button: %s", esp_err_to_name(err));
        vTaskDelete(nullptr);
        return;
    }
    BootButton button;
    BootGesture gesture;

    while (true) {
        bool pressed = gpio_get_level(kBootButtonGpio) == 0;
        int64_t now_us = esp_timer_get_time();

        const auto button_action = button.update(pressed, now_us);
        if (button_action == BootButton::Action::short_press) oled_display_wake();
        const auto action = gesture.update(button_action, now_us);
        if (action == BootGesture::Action::short_press) {
            (void)bridge::matter::request_window(bridge::matter::WindowAction::open_if_uncommissioned);
        } else if (action == BootGesture::Action::double_press) {
            bridge::web_auth::begin_setup();
        } else if (action == BootGesture::Action::factory_reset) {
            ESP_LOGW(TAG, "BOOT held for 10 seconds; starting factory reset");
            bridge_factory_reset();
            vTaskDelay(pdMS_TO_TICKS(100));
        }

        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

static void start_web_mdns(void)
{
    if (s_web_mdns_started) {
        return;
    }

    mdns_instance_name_set("BaldPower Matter Bridge");

    mdns_txt_item_t txt[] = {
        {"path", "/"},
        {"vendor", "BaldPower"},
        {"product", "Janus Bridge"},
    };
    esp_err_t err = mdns_service_add(
        "Janus Tuya/ Matter Bridge", "_http", "_tcp", 80, txt, 3);
    if (err == ESP_OK) {
        s_web_mdns_started = true;
        ESP_LOGI(TAG, "Web interface mDNS: http://janus.local/");
    } else if (err == ESP_ERR_INVALID_ARG) {
        ESP_LOGW(TAG, "HTTP mDNS service is already registered");
        s_web_mdns_started = true;
    } else {
        ESP_LOGI(TAG, "HTTP mDNS uses bridge hostname on shared mDNS service");
    }
}

static void log_station_ip(void)
{
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!netif) {
        ESP_LOGI(TAG, "Wi-Fi station IP unavailable");
        return;
    }

    esp_netif_ip_info_t ip_info;
    if (esp_netif_get_ip_info(netif, &ip_info) == ESP_OK) {
        char ip[16];
        esp_ip4addr_ntoa(&ip_info.ip, ip, sizeof(ip));
        ESP_LOGI(TAG, "Web interface IP: %s", ip);
        start_web_mdns();
    }
}

static void got_ip_handler(void *arg,
                           esp_event_base_t event_base,
                           int32_t event_id,
                           void *event_data)
{
    (void)arg;
    (void)event_base;
    (void)event_id;
    (void)event_data;
    log_station_ip();
}

static esp_err_t initialize_matter_identity(bool preserve_on_failure)
{
    esp_err_t err = nvs_flash_init_partition("fctry");
    if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
        err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        if (!preserve_on_failure) {
            err = nvs_flash_erase_partition("fctry");
            if (err == ESP_OK) {
                err = nvs_flash_init_partition("fctry");
            }
        }
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Factory partition initialization failed: %d", err);
        return err;
    }

    nvs_handle_t handle;
    err = nvs_open_from_partition(
        "fctry", "chip-factory", NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Factory partition unavailable: %d", err);
        return err;
    }

    err = nvs_set_str(handle, "vendor-name", "BaldPower");
    if (err == ESP_OK) {
        err = nvs_set_str(handle, "product-name", "Janus Bridge");
    }
    if (err == ESP_OK) {
        err = nvs_set_str(handle, "product-label", "Janus Bridge");
    }
    if (err == ESP_OK) {
        err = nvs_set_u32(handle, "vendor-id", 0xFFF1);
    }
    if (err == ESP_OK) {
        err = nvs_set_u32(handle, "product-id", 0x8001);
    }
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }

    nvs_close(handle);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Matter identity: BaldPower / Janus Bridge");
    }
    return err;
}

static esp_err_t app_attribute_update_cb(
    callback_type_t type,
    uint16_t endpoint_id,
    uint32_t cluster_id,
    uint32_t attribute_id,
    esp_matter_attr_val_t *val,
    void *priv_data)
{
    if (type == PRE_UPDATE) {
        if (cluster_id == OnOff::Id &&
            attribute_id == OnOff::Attributes::OnOff::Id) {
            if (tuya_bridge_lookup_endpoint(endpoint_id).dev_idx != 0xffff) {
                bridge::led::indicate_activity(bridge::led::State::matter);
                return tuya_bridge_send_attribute(endpoint_id, cluster_id, attribute_id, *val);
            }
        }
        if (cluster_id == chip::app::Clusters::LevelControl::Id &&
            attribute_id == chip::app::Clusters::LevelControl::Attributes::CurrentLevel::Id) {
            if (tuya_bridge_lookup_endpoint(endpoint_id).dev_idx != 0xffff) {
                bridge::led::indicate_activity(bridge::led::State::matter);
                return tuya_bridge_send_attribute(endpoint_id, cluster_id, attribute_id, *val);
            }
        }
        ESP_LOGD(TAG,
                 "Unmapped Matter update endpoint=%u cluster=0x%08lx attribute=0x%08lx",
                 endpoint_id,
                 static_cast<unsigned long>(cluster_id),
                 static_cast<unsigned long>(attribute_id));
    }

    return ESP_OK;
}

static void app_event_cb(const ChipDeviceEvent *event, intptr_t arg)
{
    switch (event->Type) {
    case chip::DeviceLayer::DeviceEventType::kInterfaceIpAddressChanged:
        log_station_ip();
        break;
    case chip::DeviceLayer::DeviceEventType::kCommissioningComplete:
        ESP_LOGI(TAG, "Commissioning complete");
        break;
    case chip::DeviceLayer::DeviceEventType::kFailSafeTimerExpired:
        ESP_LOGI(TAG, "Commissioning failed");
        break;
    case chip::DeviceLayer::DeviceEventType::kFactoryReset:
        ESP_LOGW(TAG, "Matter factory reset requested; erasing bridge NVS");
        erase_bridge_nvs();
        break;
    default:
        break;
    }
}

extern "C" void app_main()
{
    tuya_log_capture_start();
    bool ota_pending = false;
    esp_err_t validation_err = bridge::ota::start_validation(ota_pending);
    if (validation_err != ESP_OK) {
        ESP_LOGE(TAG, "OTA validation initialization failed: %s", esp_err_to_name(validation_err));
        return;
    }

    esp_err_t event_loop_err = esp_event_loop_create_default();
    if (event_loop_err != ESP_OK &&
        event_loop_err != ESP_ERR_INVALID_STATE) {
        ESP_ERROR_CHECK(event_loop_err);
    }
    ESP_ERROR_CHECK(esp_event_handler_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, got_ip_handler, nullptr));

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        if (ota_pending) {
            ESP_LOGE(TAG, "NVS initialization failed during OTA validation; preserving data");
            bridge::ota::finish_validation(false);
            return;
        }
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    err = bridge::led::initialize_settings();
    if (err == ESP_OK) err = bridge::led::start();
    if (err != ESP_OK) ESP_LOGE(TAG, "Status LED unavailable: %s", esp_err_to_name(err));
    err = oled::initialize_settings();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OLED settings unavailable; keeping display on");
    }
    err = initialize_matter_identity(ota_pending);
    if (err != ESP_OK && ota_pending) {
        bridge::ota::finish_validation(false);
        return;
    }
    ESP_ERROR_CHECK_WITHOUT_ABORT(err);

    node::config_t node_config;
    node_t *node = node::create(&node_config, app_attribute_update_cb, nullptr);
    if (!node) {
        ESP_LOGE(TAG, "Failed to create Matter node");
        bridge::ota::finish_validation(false);
        return;
    }

    aggregator::config_t aggregator_config;
    endpoint_t *aggregator =
        aggregator::create(node, &aggregator_config, ENDPOINT_FLAG_NONE, nullptr);
    if (!aggregator) {
        ESP_LOGE(TAG, "Failed to create Matter bridge aggregator");
        bridge::ota::finish_validation(false);
        return;
    }

    err = esp_matter::start(app_event_cb);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start Matter: %d", err);
        bridge::ota::finish_validation(false);
        return;
    }
    bridge::led::set_matter_ready();

    esp_err_t bridge_err = tuya_bridge_init(node, aggregator);
    if (bridge_err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize Tuya bridge: %d", bridge_err);
        bridge::ota::finish_validation(false);
        return;
    }

    if (xTaskCreate(
        boot_button_task,
        "boot-button",
        4096,
        nullptr,
        4,
        nullptr) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create BOOT button task");
        if (ota_pending) {
            bridge::ota::finish_validation(false);
            return;
        }
    }

    err = tuya_web_server_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start local web server: %d", err);
        if (ota_pending) {
            bridge::ota::finish_validation(false);
            return;
        }
    }
    oled_display_start();

#if CONFIG_ENABLE_CHIP_SHELL
    esp_matter::console::diagnostics_register_commands();
    esp_matter::console::wifi_register_commands();
    esp_matter::console::factoryreset_register_commands();
    esp_matter::console::init();
#endif

    ESP_LOGI(TAG, "Matter bridge started for ESP32-S3 N16R8");
    bridge::ota::finish_validation(true);
    bridge::led::set_booting(false);
}
