#pragma once
#include "lvgl.h"
#include <stdint.h>

// LIGHTS page: four interior lights (Shelly zones 1-4: cab, front, living, rear) on the left and
// four exterior work lights (relays 1-4: front, left, right, rear) on the right. A tap flips the
// button at once and sends the command; the next status broadcast corrects it if needed.
void create_lights_page(lv_obj_t *page);

// Status from the Shelly (interior) or the work lights controller (exterior)
void lights_set_state(bool exterior, uint8_t idx, bool on);
