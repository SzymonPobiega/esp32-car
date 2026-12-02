#pragma once

#include "lvgl.h"

// Self-check page: a console log that checks every connector and actuator board, blinks the
// four exterior lights one by one (each must be confirmed by the work lights controller), and
// ends with REACTOR / SENSORS ONLINE and ALL SYSTEMS NOMINAL.
void create_diag_page(lv_obj_t *page);

// Runs (or restarts) the checks; on_pass is called once everything passed
void diag_start(void (*on_pass)());

// Stops a run, e.g. when another tab is selected; switches off a light left on by the test
void diag_stop();

bool diag_running();
