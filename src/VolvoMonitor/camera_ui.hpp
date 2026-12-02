#pragma once
#include "lvgl.h"

// Camera bar: the metal column on the left with one large button per camera input
// (rear high, rear low, front high, front low). The selected one is lit. Visible on every page.
void create_camera_bar(lv_obj_t *scr, lv_coord_t x, lv_coord_t w, lv_coord_t h);

// Lights the button of camera idx (0-3) and sends the selection
void camera_bar_select(uint8_t idx);

// Currently selected camera (0-3)
uint8_t camera_bar_selected();
