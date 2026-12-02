// VolvoMonitor: the 5" dashboard in the Volvo's cab (JC8048W550C, ESP32-S3, 800x480).
//
// Fallout look shared with ToyotaMonitor: camera buttons in a metal bar on the left, tab
// buttons on the right, the CRT with the pages between them and the battery / connector status
// bar under it. Pages: TYRES, GYRO, LIGHTS and the self-check behind the cog. After a passed
// self-check the dashboard cycles TYRES and GYRO every 30 s until a tab is picked.

#include <Arduino.h>
#include "lvgl.h"
#include <esp_display_panel.hpp>
#include <WiFi.h>
#include <esp_mac.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include "ContractsInclude.hpp"
#include "fo_theme.hpp"
#include "gauge_ui.hpp"
#include "tpms_data.hpp"
#include "attitude_ui.hpp"
#include "bms_ui.hpp"
#include "link_indicator.hpp"
#include "camera_ui.hpp"
#include "lights_ui.hpp"
#include "diag_ui.hpp"
#include "espnow_retry.hpp"
#include "volvo_io.hpp"
#include "sound.hpp"

using namespace esp_panel::board;
using namespace esp_panel::drivers;

#if LV_COLOR_DEPTH != 16
#error "Set LV_COLOR_DEPTH to 16 (RGB565) in lv_conf.h"
#endif

// ---------------------------------------------------------------------------------------------
// Radio side (volvo_io.hpp)

volatile uint32_t gyro_last_update = 0;
volatile uint32_t worklights_last_update = 0;
volatile uint32_t lights_last_update = 0;
const volatile uint32_t *camera_ack_ms = nullptr;
const volatile uint32_t *bridge_ack_ms = nullptr;
volatile int16_t worklight_state[4] = { 0, 0, 0, 0 };
bool espnow_ready = false;

// The camera controller switches on any packet, so its keep-alive repeats the selection; the
// Shelly bridge forwards only LIGHT_SWITCH, so it gets the (otherwise unused) keep-alive type.
// Both keep-alives exist for their acknowledgement, which drives the CAM and LIGHT lamps.
static const uint32_t KEEPALIVE_MS = 5000;

// ESP-NOW callbacks run on the Wi-Fi task; LVGL is only touched from loop(), so packets for
// the UI wait here
static portMUX_TYPE rx_mux = portMUX_INITIALIZER_UNLOCKED;
static Contracts::BmsPacket pending_bms;
static bool bms_pending = false;
static float pending_pitch, pending_roll;
static bool gyro_pending = false;
static Contracts::WorkLightsStatusPacket pending_work;
static bool work_pending = false;
static Contracts::LightsStatusPacket pending_lights;
static bool lights_pending = false;

void send_worklight(uint8_t idx, bool on)
{
  Contracts::WorkLightsSwitchPacket p = { Contracts::TYPE_WORKLIGHT_SWITCH, (int16_t)(idx + 1), (int16_t)on };
  espnow_send_cached(Vehicle::LILYGO_WORKLIGHT_MAC, (uint8_t *)&p, sizeof(p));
  Serial.printf("Exterior light %u -> %s\n", idx + 1, on ? "on" : "off");
}

void send_interior_light(uint8_t idx, bool on)
{
  Contracts::LightsSwitchPacket p = { Contracts::TYPE_LIGHT_SWITCH, (int16_t)(idx + 1), (int16_t)on };
  espnow_send_cached(Vehicle::SHELLY_BRIDGE_MAC, (uint8_t *)&p, sizeof(p));
  Serial.printf("Interior light %u -> %s\n", idx + 1, on ? "on" : "off");
}

void select_camera(uint8_t idx)
{
  Contracts::CameraSelectPacket p = { Contracts::TYPE_CAMERA_SELECT, (int16_t)(idx + 1) };
  espnow_send_cached(Vehicle::LILYGO_CAMERA_MAC, (uint8_t *)&p, sizeof(p));
  Serial.printf("Camera %u\n", idx + 1);
}

static void send_keepalives()
{
  Contracts::CameraSelectPacket cam = { Contracts::TYPE_CAMERA_SELECT, (int16_t)(camera_bar_selected() + 1) };
  espnow_send_probe(Vehicle::LILYGO_CAMERA_MAC, (uint8_t *)&cam, sizeof(cam));
  int16_t keepalive = Contracts::TYPE_SHELLY_BRIDGE_KEEPALIVE;
  espnow_send_probe(Vehicle::SHELLY_BRIDGE_MAC, (uint8_t *)&keepalive, sizeof(keepalive));
}

template <typename T>
static bool is_packet(const uint8_t *data, int len, int16_t type)
{
  return len == (int)sizeof(T) && data[0] == (uint8_t)type;
}

static void on_espnow_recv(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
  if (len < 2) return;
  uint32_t now = millis();

  if (is_packet<Contracts::TpmsPacket>(data, len, Contracts::TYPE_TPMS)) {
    Contracts::TpmsPacket in;
    memcpy(&in, data, sizeof(in));
    tpms::TpmsPacket p = { in.sequence, in.sensorId, in.pressure, in.temp };
    tpms::handleTpms(p);
  } else if (is_packet<Contracts::GyroAnglePacket>(data, len, Contracts::TYPE_GYRO_ANGLE)) {
    Contracts::GyroAnglePacket p;
    memcpy(&p, data, sizeof(p));
    portENTER_CRITICAL(&rx_mux);
    pending_pitch = p.pitch_deg / 100.0f;
    pending_roll = p.roll_deg / 100.0f;
    gyro_pending = true;
    portEXIT_CRITICAL(&rx_mux);
    gyro_last_update = now;
  } else if (is_packet<Contracts::BmsPacket>(data, len, Contracts::TYPE_BMS)) {
    portENTER_CRITICAL(&rx_mux);
    memcpy(&pending_bms, data, sizeof(pending_bms));
    bms_pending = true;
    portEXIT_CRITICAL(&rx_mux);
  } else if (is_packet<Contracts::WorkLightsStatusPacket>(data, len, Contracts::TYPE_WORKLIGHT_STATUS)) {
    Contracts::WorkLightsStatusPacket p;
    memcpy(&p, data, sizeof(p));
    worklight_state[0] = p.relay1;
    worklight_state[1] = p.relay2;
    worklight_state[2] = p.relay3;
    worklight_state[3] = p.relay4;
    portENTER_CRITICAL(&rx_mux);
    pending_work = p;
    work_pending = true;
    portEXIT_CRITICAL(&rx_mux);
    worklights_last_update = now;
  } else if (is_packet<Contracts::LightsStatusPacket>(data, len, Contracts::TYPE_LIGHT_STATUS)) {
    portENTER_CRITICAL(&rx_mux);
    memcpy(&pending_lights, data, sizeof(pending_lights));
    lights_pending = true;
    portEXIT_CRITICAL(&rx_mux);
    lights_last_update = now;
  }
}

// Applies what the callback buffered to the UI (loop() task)
static void apply_received()
{
  Contracts::BmsPacket bms;
  Contracts::WorkLightsStatusPacket work;
  Contracts::LightsStatusPacket lights;
  float pitch = 0, roll = 0;
  bool got_bms, got_gyro, got_work, got_lights;

  portENTER_CRITICAL(&rx_mux);
  got_bms = bms_pending;       bms = pending_bms;       bms_pending = false;
  got_gyro = gyro_pending;     pitch = pending_pitch;   roll = pending_roll;  gyro_pending = false;
  got_work = work_pending;     work = pending_work;     work_pending = false;
  got_lights = lights_pending; lights = pending_lights; lights_pending = false;
  portEXIT_CRITICAL(&rx_mux);

  if (got_bms) bms_bar_update(bms);
  if (got_gyro) attitude_update(pitch, roll);
  if (got_work) {
    int16_t r[4] = { work.relay1, work.relay2, work.relay3, work.relay4 };
    for (int i = 0; i < 4; i++) lights_set_state(true, i, r[i]);
  }
  if (got_lights) {
    int16_t z[4] = { lights.zone1, lights.zone2, lights.zone3, lights.zone4 };
    for (int i = 0; i < 4; i++) lights_set_state(false, i, z[i]);
  }
}

static bool init_espnow()
{
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();

  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  Serial.printf("ESP-NOW (STA) MAC: %02X:%02X:%02X:%02X:%02X:%02X\n",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW init failed");
    return false;
  }
  esp_now_register_recv_cb(on_espnow_recv);
  if (!espnow_retry_init()) Serial.println("Retry layer init failed");

  const uint8_t *peers[] = { Vehicle::LILYGO_CAMERA_MAC, Vehicle::LILYGO_WORKLIGHT_MAC, Vehicle::SHELLY_BRIDGE_MAC };
  bool ok = true;
  for (const uint8_t *peer : peers) {
    esp_now_peer_info_t info = {};
    memcpy(info.peer_addr, peer, 6);
    info.channel = 0;   // current channel
    info.encrypt = false;
    if (esp_now_add_peer(&info) != ESP_OK) {
      Serial.println("Failed to add an ESP-NOW peer");
      ok = false;
    }
  }
  return ok;
}

// ---------------------------------------------------------------------------------------------
// Display (ESP32_Display_Panel board support for the JC8048W550C)

Board *board = nullptr;
static LCD *lcd = nullptr;
static Touch *touch = nullptr;

static lv_disp_draw_buf_t draw_buf;

// Render timing for tuning, toggled with T on the serial port: prints every lv_timer_handler
// pass over 20 ms and how much of it went to copying into the frame buffer
static bool report_refresh = false;
static uint32_t flush_us = 0;

static void disp_flush(lv_disp_drv_t *disp, const lv_area_t *area, lv_color_t *color_p)
{
  uint32_t t0 = micros();
  int32_t w = area->x2 - area->x1 + 1;
  int32_t h = area->y2 - area->y1 + 1;
  if (w > 0 && h > 0) lcd->drawBitmap(area->x1, area->y1, w, h, reinterpret_cast<const uint8_t *>(color_p));
  flush_us += micros() - t0;
  lv_disp_flush_ready(disp);
}

static void touch_read(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
  TouchPoint p;
  if (touch && touch->readPoints(&p, 1, 0) > 0) {
    data->state = LV_INDEV_STATE_PRESSED;
    data->point.x = p.x;
    data->point.y = p.y;
  } else {
    data->state = LV_INDEV_STATE_RELEASED;
  }
}

static void init_display()
{
  board = new Board();
  assert(board->begin());
  lcd = board->getLCD();
  touch = board->getTouch();
  if (auto bl = board->getBacklight()) {
    bl->on();
    bl->setBrightness(50);
  }

  int lcd_w = lcd->getFrameWidth();
  int lcd_h = lcd->getFrameHeight();
  Serial.printf("LCD: %dx%d\n", lcd_w, lcd_h);

  lv_init();
  const int lines = 40;
  size_t px = lcd_w * lines;
  // Rendering into internal RAM is much faster than into PSRAM; PSRAM only as a fallback
  auto alloc = [](size_t bytes) {
    void *p = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    return (lv_color_t *)(p ? p : heap_caps_malloc(bytes, MALLOC_CAP_8BIT));
  };
  lv_color_t *buf1 = alloc(px * sizeof(lv_color_t));
  lv_color_t *buf2 = alloc(px * sizeof(lv_color_t));
  assert(buf1 && buf2);
  Serial.printf("Draw buffers %s, internal free %u\n",
                esp_ptr_external_ram(buf2) ? "in PSRAM" : "internal",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  lv_disp_draw_buf_init(&draw_buf, buf1, buf2, px);

  static lv_disp_drv_t disp_drv;
  lv_disp_drv_init(&disp_drv);
  disp_drv.hor_res = lcd_w;
  disp_drv.ver_res = lcd_h;
  disp_drv.flush_cb = disp_flush;
  disp_drv.draw_buf = &draw_buf;
  // The panel is mounted upside down
  disp_drv.sw_rotate = 1;
  disp_drv.rotated = LV_DISP_ROT_180;
  lv_disp_drv_register(&disp_drv);

  static lv_indev_drv_t indev_drv;
  lv_indev_drv_init(&indev_drv);
  indev_drv.type = LV_INDEV_TYPE_POINTER;
  indev_drv.read_cb = touch_read;
  lv_indev_drv_register(&indev_drv);
}

// ---------------------------------------------------------------------------------------------
// Pages and the tab bar

// TYRES, GYRO and LIGHTS have tab buttons; the self-check sits behind the cog. Cycle mode
// rotates the first kCyclePages. Room is left in the tab bar for DRIVE (tacho) and HEAT.
enum Page { PAGE_TYRES, PAGE_GYRO, PAGE_LIGHTS, PAGE_DIAG, kPages };
static const int kTabPages = 3;
static const int kCyclePages = 2;
static const char *const kTabNames[kTabPages] = { "TYRES", "GYRO", "LIGHTS" };
static const uint32_t CYCLE_MS = 30000;

static lv_obj_t *pages[kPages];
static lv_obj_t *tab_buttons[kTabPages];
static lv_obj_t *diag_button;
static lv_obj_t *cycle_button;
static lv_timer_t *cycle_timer;
static int current_page = PAGE_TYRES;
static bool cycling = false;

static void show_page(int index)
{
  current_page = index;
  if (index != PAGE_DIAG) diag_stop();   // leaving the self-check stops a run

  for (int i = 0; i < kPages; i++) {
    if (i == index) lv_obj_clear_flag(pages[i], LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(pages[i], LV_OBJ_FLAG_HIDDEN);
  }
  // The active tab's lamp is red, or yellow while cycling
  for (int i = 0; i < kTabPages; i++) fo::metal_button_set(tab_buttons[i], i == index, cycling);
  fo::metal_button_set(diag_button, index == PAGE_DIAG);
}

static void set_cycling(bool on)
{
  cycling = on;
  fo::metal_button_set(cycle_button, on);
  if (on) {
    lv_timer_reset(cycle_timer);
    lv_timer_resume(cycle_timer);
  } else {
    lv_timer_pause(cycle_timer);
  }
}

static void cycle_timer_cb(lv_timer_t *)
{
  show_page(current_page >= kCyclePages - 1 ? 0 : current_page + 1);
}

// A manual pick ends cycle mode and stays on that tab
static void tab_clicked_cb(lv_event_t *e)
{
  set_cycling(false);
  show_page((int)(intptr_t)lv_event_get_user_data(e));
}

static void cycle_clicked_cb(lv_event_t *)
{
  set_cycling(!cycling);
  // The cycle doesn't include LIGHTS or the self-check
  show_page(cycling && current_page >= kCyclePages ? 0 : current_page);
}

static void diagnostics_passed()
{
  set_cycling(true);
  show_page(PAGE_TYRES);
}

static void start_diagnostics()
{
  set_cycling(false);
  show_page(PAGE_DIAG);
  diag_start(diagnostics_passed);
}

static void diag_clicked_cb(lv_event_t *)
{
  start_diagnostics();
}

// Swiping left / right steps through the tabs; like a tap it ends cycle mode
static void gesture_cb(lv_event_t *)
{
  lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_get_act());
  if (dir != LV_DIR_LEFT && dir != LV_DIR_RIGHT) return;
  lv_indev_wait_release(lv_indev_get_act());   // a swipe that started on a button must not click it

  int next;
  if (current_page >= kTabPages) next = dir == LV_DIR_LEFT ? 0 : kTabPages - 1;
  else next = (current_page + (dir == LV_DIR_LEFT ? 1 : kTabPages - 1)) % kTabPages;
  set_cycling(false);
  show_page(next);
}

static void create_tab_bar(lv_obj_t *scr)
{
  lv_obj_t *bar = fo::metal_panel(scr, fo::SCREEN_W - fo::SIDE_W, 0, fo::SIDE_W, fo::SCREEN_H);
  lv_obj_set_style_pad_all(bar, 8, 0);
  lv_obj_set_style_pad_row(bar, 10, 0);
  lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

  for (int i = 0; i < kTabPages; i++) {
    tab_buttons[i] = fo::metal_button(bar, kTabNames[i], lv_pct(100), 0);
    lv_obj_set_flex_grow(tab_buttons[i], 1);
    lv_obj_add_event_cb(tab_buttons[i], tab_clicked_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
  }

  // Cog (self-check) and loop (cycle mode) side by side under the tabs
  lv_obj_t *row = fo::box(bar);
  lv_obj_set_size(row, lv_pct(100), 64);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_coord_t w = (fo::SIDE_W - 16 - 8) / 2;
  diag_button = fo::metal_button(row, LV_SYMBOL_SETTINGS, w, 64, false, &lv_font_montserrat_36);
  lv_obj_add_event_cb(diag_button, diag_clicked_cb, LV_EVENT_CLICKED, nullptr);
  cycle_button = fo::metal_button(row, LV_SYMBOL_LOOP, w, 64, false, &lv_font_montserrat_36);
  lv_obj_add_event_cb(cycle_button, cycle_clicked_cb, LV_EVENT_CLICKED, nullptr);

  cycle_timer = lv_timer_create(cycle_timer_cb, CYCLE_MS, nullptr);
  lv_timer_pause(cycle_timer);
}

static void create_status_bar(lv_obj_t *scr)
{
  lv_obj_t *status_bar = create_bms_bar(scr, fo::MAIN_X, fo::SCREEN_H - fo::FOOTER_H, fo::MAIN_W, fo::FOOTER_H);

  // Six lamps in two columns beside the battery counters
  static lv_coord_t col_dsc[] = { LV_GRID_CONTENT, LV_GRID_CONTENT, LV_GRID_TEMPLATE_LAST };
  static lv_coord_t row_dsc[] = { LV_GRID_CONTENT, LV_GRID_CONTENT, LV_GRID_CONTENT, LV_GRID_TEMPLATE_LAST };
  lv_obj_t *links = fo::box(status_bar);
  lv_obj_set_size(links, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_grid_dsc_array(links, col_dsc, row_dsc);
  lv_obj_set_style_pad_row(links, 4, 0);
  lv_obj_set_style_pad_column(links, 10, 0);
  lv_obj_set_style_pad_hor(links, 10, 0);
  lv_obj_set_style_pad_ver(links, 3, 0);
  lv_obj_set_style_bg_color(links, fo::hex(0x2a2017), 0);
  lv_obj_set_style_bg_opa(links, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(links, fo::hex(fo::EDGE), 0);
  lv_obj_set_style_border_width(links, 2, 0);
  lv_obj_set_style_radius(links, 6, 0);

  struct Lamp { const char *name; const volatile uint32_t *last; uint32_t timeout_ms; };
  // TPMS pings every 5 s; BMS and gyro send every second; the work lights report every 5 s;
  // CAM and LIGHT are the acknowledgements of the 5 s keep-alives
  const Lamp lamps[] = {
    { "TPMS", &tpms::last_update, 15000 },        { "GYRO", &gyro_last_update, 10000 },
    { "BMS", &bms_last_update, 10000 },           { "CAM", camera_ack_ms, 15000 },
    { "LIGHT", bridge_ack_ms, 15000 },            { "WORK", &worklights_last_update, 15000 },
  };
  for (int i = 0; i < 6; i++) {
    lv_obj_t *l = create_link_indicator(links, lamps[i].name, lamps[i].last, lamps[i].timeout_ms);
    lv_obj_set_grid_cell(l, LV_GRID_ALIGN_START, i % 2, 1, LV_GRID_ALIGN_CENTER, i / 2, 1);
  }
}

static void build_ui()
{
  fo::init();

  lv_obj_t *scr = lv_scr_act();
  lv_obj_set_style_bg_color(scr, fo::hex(fo::FRAME_DARK), 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(scr, gesture_cb, LV_EVENT_GESTURE, nullptr);

  create_camera_bar(scr, 0, fo::SIDE_W, fo::SCREEN_H);
  create_tab_bar(scr);

  lv_obj_t *main_panel = fo::metal_panel(scr, fo::MAIN_X, 0, fo::MAIN_W, fo::MAIN_H);
  fo::add_rivets(main_panel);
  lv_obj_t *glass = fo::crt(main_panel);
  static const lv_coord_t page_pad[kPages] = { 6, 6, 10, 0 };
  for (int i = 0; i < kPages; i++) {
    pages[i] = fo::box(glass);
    lv_obj_set_size(pages[i], lv_pct(100), lv_pct(100));
    lv_obj_set_style_pad_all(pages[i], page_pad[i], 0);
  }
  create_tyres_page(pages[PAGE_TYRES]);
  create_level_page(pages[PAGE_GYRO], &gyro_last_update);
  create_lights_page(pages[PAGE_LIGHTS]);
  create_diag_page(pages[PAGE_DIAG]);

  create_status_bar(scr);
  show_page(PAGE_TYRES);
}

// ---------------------------------------------------------------------------------------------
// Serial tools: 'S' screenshot, '1'..'4' show a page, 'X' made-up readings for layout checks

// "SNAPRLE <w> <h> <runs>\n", then <runs> x [count:2][RGB565:2], little endian. Run-length
// encoded because the UART is slow and the screen is mostly flat colour.
static void send_snapshot()
{
  static uint8_t *snap = nullptr;
  uint32_t size = lv_snapshot_buf_size_needed(lv_scr_act(), LV_IMG_CF_TRUE_COLOR);
  if (!snap) snap = (uint8_t *)heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
  lv_img_dsc_t dsc;
  if (!snap || lv_snapshot_take_to_buf(lv_scr_act(), LV_IMG_CF_TRUE_COLOR, &dsc, snap, size) != LV_RES_OK) {
    Serial.println("SNAP failed");
    return;
  }
  const uint16_t *px = (const uint16_t *)snap;
  uint32_t n = dsc.header.w * dsc.header.h, runs = 0;
  for (uint32_t i = 0; i < n;) {
    uint32_t j = i + 1;
    while (j < n && px[j] == px[i] && j - i < 0xFFFF) j++;
    runs++;
    i = j;
  }
  Serial.printf("SNAPRLE %d %d %u\n", dsc.header.w, dsc.header.h, (unsigned)runs);
  uint8_t out[256];
  size_t o = 0;
  for (uint32_t i = 0; i < n;) {
    uint32_t j = i + 1;
    while (j < n && px[j] == px[i] && j - i < 0xFFFF) j++;
    uint16_t count = j - i;
    out[o++] = count & 0xFF; out[o++] = count >> 8;
    out[o++] = px[i] & 0xFF; out[o++] = px[i] >> 8;
    if (o == sizeof(out)) { Serial.write(out, o); o = 0; }
    i = j;
  }
  if (o) Serial.write(out, o);
  Serial.flush();
}

static void demo_readings()
{
  static uint32_t seq = 1000000;
  static const uint32_t pressure[] = { 245000, 242000, 260000, 258000, 251000, 175000 };
  for (int i = 0; i < 6; i++) {
    tpms::TpmsPacket p = { ++seq, Vehicle::TPMS_SENSORS[i], pressure[i], (int16_t)(1800 + 100 * i) };
    tpms::handleTpms(p);
  }
  gyro_last_update = millis();
  attitude_update(4.0f, -2.0f);
  Contracts::BmsPacket b = { Contracts::TYPE_BMS, 1330, -420, 87, 19000, 180 };
  bms_bar_update(b);
  lights_set_state(false, 2, true);
  lights_set_state(true, 0, true);
}

static void handle_serial()
{
  while (Serial.available()) {
    int c = Serial.read();
    if (c == 'S') send_snapshot();
    else if (c == 'X') demo_readings();
    else if (c == 'T') report_refresh = !report_refresh;
    else if (c == 'P') {
      static const Sound *const clips[] = {
        &snd_reactor_online, &snd_sensors_online, &snd_all_systems_nominal, nullptr
      };
      sound::play(clips);
    }
    else if (c >= '1' && c < '1' + kPages) {
      set_cycling(false);
      show_page(c - '1');
    }
  }
}

// ---------------------------------------------------------------------------------------------

void setup()
{
  Serial.begin(115200);
  Serial.println("Volvo monitor");

  // First, so the always-on amp stops picking up noise from the floating pins
  if (!sound::begin()) Serial.println("Sound init failed");

  // Acknowledgement times for the CAM and LIGHT lamps (just bookkeeping, no radio yet)
  camera_ack_ms = espnow_ack_time(Vehicle::LILYGO_CAMERA_MAC);
  bridge_ack_ms = espnow_ack_time(Vehicle::SHELLY_BRIDGE_MAC);

  init_display();
  build_ui();
  init_gauge_timer();

  espnow_ready = init_espnow();
  camera_bar_select(0);   // rear high at start, as before

  start_diagnostics();
}

void loop()
{
  static uint32_t last = millis();
  static uint32_t last_keepalive = 0;
  uint32_t now = millis();
  lv_tick_inc(now - last);
  last = now;

  apply_received();
  uint32_t t0 = micros();
  lv_timer_handler();
  if (report_refresh && micros() - t0 > 20000) {
    Serial.printf("RENDER %u ms, flush %u ms\n", (unsigned)((micros() - t0) / 1000), (unsigned)(flush_us / 1000));
  }
  flush_us = 0;
  espnow_retry_poll();

  if (espnow_ready && now - last_keepalive >= KEEPALIVE_MS) {
    last_keepalive = now;
    send_keepalives();
  }

  handle_serial();
  delay(5);
}
