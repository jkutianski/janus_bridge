#pragma once

#include <esp_err.h>

enum class DeviceChangeRecovery {
    none,
    restored,
    uncertain,
    restart_required,
};

template <typename Save, typename Apply, typename Restore, typename Quarantine>
esp_err_t apply_device_change(DeviceChangeRecovery &recovery, Save save, Apply apply,
                              Restore restore, Quarantine quarantine)
{
    recovery = DeviceChangeRecovery::none;
    esp_err_t err = save();
    if (err != ESP_OK) {
        recovery = DeviceChangeRecovery::uncertain;
        quarantine(recovery);
        return err;
    }

    err = apply();
    if (err != ESP_OK) {
        recovery = restore() == ESP_OK ? DeviceChangeRecovery::restored
                                       : DeviceChangeRecovery::uncertain;
        quarantine(recovery);
    }
    return err;
}
