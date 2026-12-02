#include "lights_ui.hpp"
#include "fo_theme.hpp"
#include "volvo_io.hpp"

static const int kLights = 4;
static const char *const kInterior[kLights] = { "CAB", "FRONT", "LIVING", "REAR" };
static const char *const kExterior[kLights] = { "FRONT", "LEFT", "RIGHT", "REAR" };

static lv_obj_t *buttons[2][kLights];   // [exterior][index]

static void show(lv_obj_t *btn, bool on)
{
    if (on) lv_obj_add_state(btn, LV_STATE_CHECKED);
    else lv_obj_clear_state(btn, LV_STATE_CHECKED);
    lv_label_set_text(lv_obj_get_child(btn, 1), on ? "ON" : "OFF");
}

static void light_clicked_cb(lv_event_t *e)
{
    intptr_t id = (intptr_t)lv_event_get_user_data(e);
    bool exterior = id >= kLights;
    uint8_t idx = id % kLights;
    lv_obj_t *btn = buttons[exterior][idx];
    bool on = !lv_obj_has_state(btn, LV_STATE_CHECKED);
    show(btn, on);
    if (exterior) send_worklight(idx, on);
    else send_interior_light(idx, on);
}

// A large CRT toggle: the name on the left, ON / OFF on the right, inverted while on
static lv_obj_t *create_toggle(lv_obj_t *parent, const char *name, intptr_t id)
{
    lv_obj_t *btn = fo::crt_button(parent, name, lv_pct(100), 0, &fo_vt323_32, false);
    lv_obj_set_flex_grow(btn, 1);
    lv_obj_t *name_label = lv_obj_get_child(btn, 0);
    lv_obj_align(name_label, LV_ALIGN_LEFT_MID, 14, 0);
    lv_obj_t *state = lv_label_create(btn);
    lv_obj_set_style_text_font(state, &fo_vt323_32, 0);
    lv_label_set_text(state, "OFF");
    lv_obj_align(state, LV_ALIGN_RIGHT_MID, -14, 0);
    lv_obj_add_event_cb(btn, light_clicked_cb, LV_EVENT_CLICKED, (void *)id);
    return btn;
}

static void create_column(lv_obj_t *page, const char *title, const char *const names[], bool exterior)
{
    lv_obj_t *col = fo::box(page);
    lv_obj_set_height(col, lv_pct(100));
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 10, 0);

    fo::label(col, &fo_vt323_24, fo::PHOSPHOR_DIM, title);
    for (int i = 0; i < kLights; i++) {
        buttons[exterior][i] = create_toggle(col, names[i], (exterior ? kLights : 0) + i);
    }
}

void create_lights_page(lv_obj_t *page)
{
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(page, 16, 0);
    create_column(page, "> INTERIOR", kInterior, false);
    create_column(page, "> EXTERIOR", kExterior, true);
}

void lights_set_state(bool exterior, uint8_t idx, bool on)
{
    if (idx >= kLights) return;
    lv_obj_t *btn = buttons[exterior][idx];
    if (lv_obj_has_state(btn, LV_STATE_CHECKED) != on) show(btn, on);
}
