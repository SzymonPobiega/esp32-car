#include "camera_ui.hpp"
#include "fo_theme.hpp"
#include "volvo_io.hpp"
#include <Arduino.h>

static const int kCameras = 4;
// Camera controller inputs 1-4, in that order
static const char *const kNames[kCameras] = { "REAR\nHIGH", "REAR\nLOW", "FRONT\nHIGH", "FRONT\nLOW" };

static lv_obj_t *buttons[kCameras];
static uint8_t selected = 0;

static void camera_clicked_cb(lv_event_t *e)
{
    camera_bar_select((uint8_t)(intptr_t)lv_event_get_user_data(e));
}

void create_camera_bar(lv_obj_t *scr, lv_coord_t x, lv_coord_t w, lv_coord_t h)
{
    lv_obj_t *bar = fo::metal_panel(scr, x, 0, w, h);
    lv_obj_set_style_pad_all(bar, 8, 0);
    lv_obj_set_style_pad_row(bar, 10, 0);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *caption = fo::label(bar, &fo_stencil_19, fo::ENGRAVED, "CAMERA");
    lv_obj_set_style_pad_top(caption, 2, 0);

    for (int i = 0; i < kCameras; i++) {
        buttons[i] = fo::metal_button(bar, kNames[i], lv_pct(100), 0);
        lv_obj_set_flex_grow(buttons[i], 1);   // four equal, tall buttons fill the column
        lv_obj_add_event_cb(buttons[i], camera_clicked_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    fo::metal_button_set(buttons[selected], true);
}

void camera_bar_select(uint8_t idx)
{
    if (idx >= kCameras) return;
    selected = idx;
    for (int i = 0; i < kCameras; i++) fo::metal_button_set(buttons[i], i == idx);
    select_camera(idx);
}

uint8_t camera_bar_selected()
{
    return selected;
}
