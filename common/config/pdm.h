#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "conf.h"

// PDM (the wifi-serv power distribution module, 16 channels): the configuration, the
// state the CAN frames report and the on/off commands.
//
// The configuration lives in NVS as JSON (LND_PDM_NVS_KEY), the protocol constants and
// the frame layout are in conf.h:
//
// {
//   "version": 1,
//   "enabled": true,
//   "base_id": "0x600",     // a number or a string, 0..LND_PDM_BASE_ID_MAX
//   "timeout": 1500,        // ms without a channel frame after which it is "no data"
//   "names": ["Fan", ...]   // up to LND_PDM_CHANNELS names, the missing ones are "CHn"
// }
//
// The state is fed by can_task (lnd_pdm_rx) and read by the widgets and the web.
// Commands (lnd_pdm_set / lnd_pdm_toggle, from the touch screen or the web) are queued
// here and drained by can_task (lnd_pdm_next_tx), which sends the control frames; the
// protection-reset sequence (0, a pause, 1) is built here.

typedef struct {
  bool enabled;
  uint16_t base_id;
  uint16_t timeout_ms;
  char names[LND_PDM_CHANNELS][LND_PDM_NAME_LEN];
} lnd_pdm_config_t;

// What one channel reports (channel numbers are 1..LND_PDM_CHANNELS).
typedef struct {
  bool valid;       // a frame came within the timeout
  bool on;          // the physical output is on (toggles in the blink mode)
  uint8_t mode;     // 0 off, 1 on, 2 blink
  uint8_t error;    // 0 none, 1 overcurrent, 2 open load, 3 short circuit
  float current_a;
  uint32_t age_ms;  // since the last frame (valid only)
} lnd_pdm_channel_t;

// The system frame (ID = base).
typedef struct {
  bool valid;
  float batt_v;
  int16_t a_sense;  // the analog input as the PDM encodes it (sensor x10 / a button / invalid)
  int8_t mcu_temp, ext_temp;
  uint16_t fault_mask;  // bit N-1 - channel N has an error
  uint32_t age_ms;
} lnd_pdm_sys_t;

// Reads the configuration from NVS (or takes the defaults: off, base 0x600, "CHn" names).
// Call after nvs_flash_init().
void lnd_pdm_init(void);

// Grows on every configuration change; can_task rebuilds its filter, ui_task rebuilds the
// screen (the channel names are on it).
uint32_t lnd_pdm_generation(void);

void lnd_pdm_get_config(lnd_pdm_config_t *out);

// Parses the JSON, checks it, stores it in NVS and makes it current. ESP_ERR_INVALID_ARG -
// it did not parse or a field is wrong (the old configuration stays).
esp_err_t lnd_pdm_apply_json(const char *json);

// The JSON of the current configuration on the heap (free() it); NULL on out of memory.
char *lnd_pdm_json_dup(void);

// Back to the defaults and the saved configuration is erased.
esp_err_t lnd_pdm_reset(void);

// ---------------------------------------------------------------------------
// Runtime (can_task feeds it)
// ---------------------------------------------------------------------------

// A received frame: taken when the ID is base..base+LND_PDM_CHANNELS of the current
// configuration, ignored otherwise. Call from the CAN task context.
void lnd_pdm_rx(uint32_t id, const uint8_t *data, uint8_t len);

// The state for the widgets and the web. ch is 1..LND_PDM_CHANNELS; out->valid is false
// for a wrong number, with no configuration or when the frame is overdue.
void lnd_pdm_get_channel(int ch, lnd_pdm_channel_t *out);
void lnd_pdm_get_sys(lnd_pdm_sys_t *out);

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------

// Wants the channel on or off (queued; the control frame goes out from can_task). Turning
// on is the protection-reset sequence when a plain "1" could be ignored by the PDM (the
// last control frame of the dash already had the bit set, or none was sent yet).
void lnd_pdm_set(int ch, bool on);

// The channel switch of the touch screen (and of the web): off -> on, on/blinking -> off; a
// fault means "on, but tripped", so it turns the channel on (with the protection-reset sequence).
// Returns the requested state (for the web reply).
bool lnd_pdm_toggle(int ch);

// can_task drains the queue: true - a control frame (mask/value, one channel) is due and
// was taken; send it to ID base + LND_PDM_CONTROL_ID_OFFSET, DLC 4, big-endian.
//the value carries the same bits as the mask: bit i set = channel i+1 on
bool lnd_pdm_next_tx(int64_t now_ms, uint16_t *mask, uint16_t *value);
