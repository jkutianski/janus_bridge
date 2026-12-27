#pragma once

#include <esp_lcd_panel_ops.h>

namespace oled {

enum class Controller { sh1106, ssd1306 };

inline esp_err_t configure_orientation(esp_lcd_panel_handle_t panel, Controller controller,
                                       bool rotate_180)
{
    if (controller == Controller::sh1106 && !rotate_180) return ESP_OK;
    const bool mirror = (controller == Controller::ssd1306) != rotate_180;
    return esp_lcd_panel_mirror(panel, mirror, mirror);
}

} // namespace oled
