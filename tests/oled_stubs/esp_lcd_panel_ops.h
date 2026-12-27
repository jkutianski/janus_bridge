#pragma once

#include <esp_err.h>

struct test_lcd_panel;
using esp_lcd_panel_handle_t = test_lcd_panel *;
esp_err_t esp_lcd_panel_mirror(esp_lcd_panel_handle_t panel, bool mirror_x, bool mirror_y);
