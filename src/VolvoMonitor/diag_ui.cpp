#include "diag_ui.hpp"
#include "fo_theme.hpp"
#include "tpms_data.hpp"
#include "bms_ui.hpp"
#include "volvo_io.hpp"
#include "sound.hpp"
#include <Arduino.h>
#include <string.h>

static const uint32_t TICK_MS = 50;
static const int BLINK_TICKS = 5;             // cursor blinks every 250 ms
static const uint32_t MIN_STEP_MS = 400;      // each line stays pending at least this long
static const uint32_t LINK_TIMEOUT_MS = 20000;   // connectors boot with the ignition too
static const uint32_t ACK_TIMEOUT_MS = 12000;    // keep-alives go out every 5 s
static const uint32_t LIGHT_TIMEOUT_MS = 3000;   // the work lights report a change at once
static const uint32_t LIGHT_ON_MS = 500;         // each light stays on this long
static const uint32_t PASS_DELAY_MS = 1500;      // "ALL SYSTEMS NOMINAL" stays up

static const lv_coord_t PAGE_PAD = 14;
static const lv_coord_t ROW_W = fo::CRT_W - 16 - 2 * PAGE_PAD;

enum Result { STEP_PENDING, STEP_OK, STEP_WARN, STEP_NA, STEP_FAIL, STEP_SKIP };
static const char *const kResultText[] = { "_", "OK", "WARN", "N/A", "FAIL", "SKIP" };

struct Step {
    const char *name;
    const char *ok_text;     // shown instead of OK, e.g. ONLINE for links
    uint32_t timeout_ms;
    Result (*check)(bool timed_out);
    int light;               // exterior light tested by this step, or -1
};

static lv_obj_t *log_box;
static lv_obj_t *cursor;          // blinking "_" of the pending line or the last line
static lv_obj_t *pending_result;
static int line_chars;            // VT323 is monospaced: characters per line
static int max_lines;             // lines that fit on the page

static void (*pass_cb)() = nullptr;
static bool running = false;
static int step = 0;
static uint32_t step_start = 0;
static Result results[16];

static bool in_finale = false;
static uint32_t finale_start = 0;
static int finale_event = 0;

// ---- Checks ----

static bool alive(uint32_t last, uint32_t timeout)
{
    return last != 0 && millis() - last < timeout;
}

static Result wait_for(bool ok, bool timed_out)
{
    return ok ? STEP_OK : timed_out ? STEP_FAIL : STEP_PENDING;
}

static Result check_radio(bool t)  { return espnow_ready ? STEP_OK : STEP_FAIL; }
static Result check_tpms(bool t)   { return wait_for(alive(tpms::last_update, 15000), t); }
static Result check_bms(bool t)    { return wait_for(alive(bms_last_update, 10000), t); }
static Result check_gyro(bool t)   { return wait_for(alive(gyro_last_update, 10000), t); }
static Result check_camera(bool t) { return wait_for(alive(*camera_ack_ms, 10000), t); }
static Result check_bridge(bool t) { return wait_for(alive(*bridge_ack_ms, 10000), t); }
static Result check_work(bool t)   { return wait_for(alive(worklights_last_update, 10000), t); }

// ---- Exterior light test ----
// Each light: switch on, wait for the controller to report it on, keep it on briefly, switch
// off, wait for it to report off. A light that was on before the test is switched back on.

enum LightPhase { LIGHT_START, LIGHT_WAIT_ON, LIGHT_HOLD, LIGHT_WAIT_OFF };
static LightPhase light_phase;
static uint32_t light_phase_ms;
static bool light_was_on;
static int light_lit = -1;   // light the test switched on and must switch off when stopped

static bool light_reported(int i, bool on)
{
    return worklights_last_update >= light_phase_ms && (worklight_state[i] != 0) == on;
}

static Result light_finish(int i, Result r)
{
    if (light_was_on || r == STEP_FAIL) send_worklight(i, light_was_on);
    light_lit = -1;
    return r;
}

static Result check_light(int i)
{
    uint32_t now = millis();
    switch (light_phase) {
    case LIGHT_START:
        light_was_on = worklight_state[i] != 0;
        light_phase = LIGHT_WAIT_ON;
        light_phase_ms = now;
        light_lit = i;
        send_worklight(i, true);
        return STEP_PENDING;

    case LIGHT_WAIT_ON:
        if (light_reported(i, true)) {
            light_phase = LIGHT_HOLD;
            light_phase_ms = now;
        } else if (now - light_phase_ms > LIGHT_TIMEOUT_MS) {
            return light_finish(i, STEP_FAIL);
        }
        return STEP_PENDING;

    case LIGHT_HOLD:
        if (now - light_phase_ms >= LIGHT_ON_MS) {
            light_phase = LIGHT_WAIT_OFF;
            light_phase_ms = now;
            send_worklight(i, false);
        }
        return STEP_PENDING;

    case LIGHT_WAIT_OFF:
        if (light_reported(i, false)) return light_finish(i, STEP_OK);
        if (now - light_phase_ms > LIGHT_TIMEOUT_MS) return light_finish(i, STEP_FAIL);
        return STEP_PENDING;
    }
    return STEP_PENDING;
}

static const Step kSteps[] = {
    { "ESP-NOW RADIO",   "ONLINE", 0,               check_radio,  -1 },
    { "TPMS CONNECTOR",  "ONLINE", LINK_TIMEOUT_MS, check_tpms,   -1 },
    { "BMS CONNECTOR",   "ONLINE", LINK_TIMEOUT_MS, check_bms,    -1 },
    { "GYRO CONNECTOR",  "ONLINE", LINK_TIMEOUT_MS, check_gyro,   -1 },
    { "CAMERA SWITCH",   "ONLINE", ACK_TIMEOUT_MS,  check_camera, -1 },
    { "LIGHTS BRIDGE",   "ONLINE", ACK_TIMEOUT_MS,  check_bridge, -1 },
    { "WORK LIGHTS",     "ONLINE", LINK_TIMEOUT_MS, check_work,   -1 },
    { "FRONT LIGHT",     "OK",     0,               nullptr,       0 },
    { "LEFT LIGHT",      "OK",     0,               nullptr,       1 },
    { "RIGHT LIGHT",     "OK",     0,               nullptr,       2 },
    { "REAR LIGHT",      "OK",     0,               nullptr,       3 },
};
static const int kStepCount = sizeof(kSteps) / sizeof(kSteps[0]);
static const int WORK_LIGHTS_STEP = 6;

// ---- Log lines ----

// Like a console, the oldest lines scroll away when the page is full
static void make_room()
{
    while ((int)lv_obj_get_child_cnt(log_box) >= max_lines) {
        lv_obj_del(lv_obj_get_child(log_box, 0));
    }
}

static lv_obj_t *add_line(const char *text, uint32_t color)
{
    make_room();
    lv_obj_t *l = fo::label(log_box, &fo_vt323_24, color, text);
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(l, ROW_W);
    return l;
}

// "> NAME ........      OK": the result is right-aligned in its own label so the
// column lines up and FAIL can be inverted
static const int RESULT_CHARS = 8;   // " ONLINE" plus the inverted block's padding

static lv_obj_t *add_step_line(const char *name)
{
    make_room();
    lv_obj_t *row = fo::box(log_box);
    lv_obj_set_size(row, ROW_W, LV_SIZE_CONTENT);

    char buf[80];
    int len = snprintf(buf, sizeof(buf), "> %s ", name);
    int width = line_chars - RESULT_CHARS;
    while (len < width && len < (int)sizeof(buf) - 1) buf[len++] = '.';
    buf[len] = 0;
    lv_obj_t *text = fo::label(row, &fo_vt323_24, fo::PHOSPHOR, buf);
    lv_obj_align(text, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *result = fo::label(row, &fo_vt323_24, fo::PHOSPHOR, "_");
    lv_obj_set_style_bg_color(result, fo::hex(fo::PHOSPHOR), 0);
    lv_obj_set_style_pad_hor(result, 3, 0);
    lv_obj_align(result, LV_ALIGN_RIGHT_MID, 0, 0);
    return result;
}

static void set_result(lv_obj_t *label, Result r, const char *ok_text = "OK")
{
    lv_label_set_text(label, r == STEP_OK ? ok_text : kResultText[r]);
    bool inverted = r == STEP_FAIL;
    lv_obj_set_style_bg_opa(label, inverted ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_text_color(label, fo::hex(inverted ? fo::CRT_BG : r == STEP_OK ? fo::PHOSPHOR : fo::PHOSPHOR_DIM), 0);
}

// Last line with the blinking cursor after it
static void final_line(const char *text)
{
    make_room();
    lv_obj_t *row = fo::box(log_box);
    lv_obj_set_size(row, ROW_W, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    fo::label(row, &fo_vt323_24, fo::PHOSPHOR, text);
    cursor = fo::label(row, &fo_vt323_24, fo::PHOSPHOR, "_");
}

static void begin_step()
{
    step_start = millis();
    light_phase = LIGHT_START;
    pending_result = add_step_line(kSteps[step].name);
    cursor = pending_result;
}

// ---- Finale ----
// After the real checks pass: lines that appear as their voice clip starts and go ONLINE
// as it ends, then ALL SYSTEMS NOMINAL with the last clip, then the pass callback

struct FinaleLine {
    const char *name;
    const Sound *sound;
};
static const FinaleLine kFinale[] = {
    { "REACTOR", &snd_reactor_online },
    { "SENSORS", &snd_sensors_online },
};
static const int kFinaleCount = sizeof(kFinale) / sizeof(kFinale[0]);

static void start_finale()
{
    static const Sound *sequence[kFinaleCount + 2];
    for (int i = 0; i < kFinaleCount; i++) sequence[i] = kFinale[i].sound;
    sequence[kFinaleCount] = &snd_all_systems_nominal;
    sequence[kFinaleCount + 1] = nullptr;
    sound::play(sequence);

    add_line("", fo::PHOSPHOR);
    in_finale = true;
    finale_start = millis();
    finale_event = 0;
}

// Time of a finale event since the finale started: line, ONLINE, line, ONLINE, NOMINAL,
// then the pass PASS_DELAY_MS after the last clip
static uint32_t finale_event_ms(int event)
{
    uint32_t t = 0;
    for (int i = 0; i < event / 2 && i < kFinaleCount; i++) {
        t += sound::duration_ms(*kFinale[i].sound) + sound::GAP_MS;
    }
    if (event < 2 * kFinaleCount && event % 2 == 1) {
        t += sound::duration_ms(*kFinale[event / 2].sound);
    }
    if (event == 2 * kFinaleCount + 1) {
        t += sound::duration_ms(snd_all_systems_nominal) + PASS_DELAY_MS;
    }
    return t;
}

static void finale_tick()
{
    while (millis() - finale_start >= finale_event_ms(finale_event)) {
        int e = finale_event++;
        if (e < 2 * kFinaleCount) {
            if (e % 2 == 0) {
                pending_result = add_step_line(kFinale[e / 2].name);
                cursor = pending_result;
            } else {
                // The label was the blinking cursor; stop blinking it, or it can stay
                // hidden when the next line takes the cursor
                cursor = nullptr;
                lv_obj_clear_flag(pending_result, LV_OBJ_FLAG_HIDDEN);
                set_result(pending_result, STEP_OK, "ONLINE");
            }
        } else if (e == 2 * kFinaleCount) {
            add_line("", fo::PHOSPHOR);
            final_line("> ALL SYSTEMS NOMINAL");
        } else {
            in_finale = false;
            running = false;
            if (pass_cb) pass_cb();
            return;
        }
    }
}

static void diag_timer_cb(lv_timer_t *)
{
    // Blink the cursor
    static int ticks = 0;
    if (++ticks >= BLINK_TICKS) {
        ticks = 0;
        static bool phase = false;
        phase = !phase;
        if (cursor) {
            if (phase) lv_obj_add_flag(cursor, LV_OBJ_FLAG_HIDDEN);
            else lv_obj_clear_flag(cursor, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (!running) return;

    if (in_finale) {
        finale_tick();
        return;
    }

    uint32_t elapsed = millis() - step_start;
    if (elapsed < MIN_STEP_MS) return;

    const Step &s = kSteps[step];
    Result r;
    if (s.light >= 0 && results[WORK_LIGHTS_STEP] != STEP_OK) {
        r = STEP_SKIP;   // no work lights controller, nothing to blink
    } else if (s.light >= 0) {
        r = check_light(s.light);
    } else {
        r = s.check(elapsed >= s.timeout_ms);
    }
    if (r == STEP_PENDING) return;

    results[step] = r;
    lv_obj_clear_flag(pending_result, LV_OBJ_FLAG_HIDDEN);
    set_result(pending_result, r, s.ok_text);

    if (++step < kStepCount) {
        begin_step();
        return;
    }

    bool passed = true;
    for (int i = 0; i < kStepCount; i++) {
        if (results[i] == STEP_FAIL || results[i] == STEP_SKIP) passed = false;
    }
    if (passed) {
        start_finale();
    } else {
        add_line("", fo::PHOSPHOR);
        final_line("> CHECK FAILED. TAP COG TO RETRY");
        running = false;
    }
}

void create_diag_page(lv_obj_t *page)
{
    lv_obj_set_style_pad_all(page, PAGE_PAD, 0);
    line_chars = ROW_W / lv_font_get_glyph_width(&fo_vt323_24, '.', 0);
    max_lines = (fo::CRT_H - 16 - 2 * PAGE_PAD) / lv_font_get_line_height(&fo_vt323_24);
    if (max_lines < 6) max_lines = 12;

    log_box = fo::box(page);
    lv_obj_set_size(log_box, lv_pct(100), lv_pct(100));
    lv_obj_set_flex_flow(log_box, LV_FLEX_FLOW_COLUMN);

    lv_timer_create(diag_timer_cb, TICK_MS, nullptr);
}

void diag_start(void (*on_pass)())
{
    diag_stop();
    pass_cb = on_pass;
    lv_obj_clean(log_box);
    cursor = nullptr;
    add_line("> VOLVO 6X6 SYSTEM DIAGNOSTICS", fo::PHOSPHOR_DIM);
    add_line("", fo::PHOSPHOR);

    memset(results, 0, sizeof(results));
    step = 0;
    in_finale = false;
    running = true;
    begin_step();
}

void diag_stop()
{
    if (light_lit >= 0) {
        send_worklight(light_lit, light_was_on);
        light_lit = -1;
    }
    if (!running) return;
    running = false;
    // Clear the cursor of a line that was still waiting
    if (pending_result && strcmp(lv_label_get_text(pending_result), "_") == 0) {
        lv_obj_clear_flag(pending_result, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(pending_result, "");
    }
    in_finale = false;
    add_line("", fo::PHOSPHOR);
    add_line("> INTERRUPTED. TAP COG TO RUN", fo::PHOSPHOR);
    cursor = nullptr;
}

bool diag_running()
{
    return running;
}
