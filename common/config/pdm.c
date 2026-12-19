#include "pdm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "json_util.h"
#include "nvs.h"

static const char *TAG = "pdm";

static void drop_state(void);

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------
static lnd_pdm_config_t s_cfg;
static uint32_t s_generation;
static SemaphoreHandle_t s_mutex;

static void default_config(lnd_pdm_config_t *c)
{
  memset(c, 0, sizeof(*c));
  c->enabled = false;
  c->base_id = LND_PDM_BASE_ID_DEFAULT;
  c->timeout_ms = LND_PDM_TIMEOUT_DEFAULT_MS;
  for (int i = 0; i < LND_PDM_CHANNELS; i++)
  {
    snprintf(c->names[i], LND_PDM_NAME_LEN, "CH%d", i + 1);
  }
}

static bool parse_id(const cJSON *j, uint16_t *id)
{
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(j, "base_id");
  uint32_t x;
  if (cJSON_IsNumber(v) && v->valuedouble >= 0)
  {
    x = (uint32_t)v->valuedouble;
  }
  else if (cJSON_IsString(v) && v->valuestring != NULL && v->valuestring[0] != '\0')
  {
    char *end = NULL;
    x = strtoul(v->valuestring, &end, 0);  // "0x600" or "1536"
    if (end == NULL || *end != '\0')
    {
      return false;
    }
  }
  else
  {
    return false;
  }
  if (x > LND_PDM_BASE_ID_MAX)
  {
    return false;
  }
  *id = (uint16_t)x;
  return true;
}

// false - the JSON is broken; the result is not to be used.
static bool parse(const char *json, lnd_pdm_config_t *c)
{
  default_config(c);
  cJSON *root = cJSON_Parse(json);
  if (root == NULL)
  {
    ESP_LOGW(TAG, "JSON does not parse");
    return false;
  }
  bool ok = parse_id(root, &c->base_id);
  if (!ok)
  {
    ESP_LOGW(TAG, "bad \"base_id\" (0..0x%X)", LND_PDM_BASE_ID_MAX);
  }
  get_bool(root, "enabled", &c->enabled);
  int v = c->timeout_ms;
  get_int(root, "timeout", 100, 60000, &v);
  c->timeout_ms = (uint16_t)v;
  const cJSON *it;
  int i = 0;
  cJSON_ArrayForEach(it, cJSON_GetObjectItemCaseSensitive(root, "names"))
  {
    if (i >= LND_PDM_CHANNELS)
    {
      break;
    }
    if (cJSON_IsString(it) && it->valuestring != NULL && it->valuestring[0] != '\0')
    {
      strlcpy(c->names[i], it->valuestring, LND_PDM_NAME_LEN);
    }
    i++;
  }
  cJSON_Delete(root);
  return ok;
}

static char *nvs_load_json(void)
{
  nvs_handle_t h;
  if (nvs_open(LND_CONFIG_NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK)
  {
    return NULL;
  }
  size_t len = 0;
  char *buf = NULL;
  if (nvs_get_blob(h, LND_PDM_NVS_KEY, NULL, &len) == ESP_OK && len > 0 && len <= LND_PDM_JSON_MAX)
  {
    buf = malloc(len + 1);
    if (buf && nvs_get_blob(h, LND_PDM_NVS_KEY, buf, &len) == ESP_OK)
    {
      buf[len] = '\0';
    }
    else
    {
      free(buf);
      buf = NULL;
    }
  }
  nvs_close(h);
  return buf;
}

static esp_err_t nvs_save_json(const char *json)
{
  nvs_handle_t h;
  esp_err_t err = nvs_open(LND_CONFIG_NVS_NAMESPACE, NVS_READWRITE, &h);
  if (err != ESP_OK)
  {
    return err;
  }
  err = nvs_set_blob(h, LND_PDM_NVS_KEY, json, strlen(json));
  if (err == ESP_OK)
  {
    err = nvs_commit(h);
  }
  nvs_close(h);
  return err;
}

// The JSON of a configuration (apply_json saves what it was given; this is for reset and
// json_dup when nothing was saved).
static char *config_json_dup(const lnd_pdm_config_t *c)
{
  cJSON *root = cJSON_CreateObject();
  if (root == NULL)
  {
    return NULL;
  }
  cJSON_AddNumberToObject(root, "version", 1);
  cJSON_AddBoolToObject(root, "enabled", c->enabled);
  char id[8];
  snprintf(id, sizeof(id), "0x%X", c->base_id);
  cJSON_AddStringToObject(root, "base_id", id);
  cJSON_AddNumberToObject(root, "timeout", c->timeout_ms);
  cJSON *names = cJSON_AddArrayToObject(root, "names");
  for (int i = 0; i < LND_PDM_CHANNELS; i++)
  {
    cJSON_AddItemToArray(names, cJSON_CreateString(c->names[i]));
  }
  char *json = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  return json;
}

static void set_current(const lnd_pdm_config_t *c)
{
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  s_cfg = *c;
  s_generation++;
  xSemaphoreGive(s_mutex);
}

void lnd_pdm_init(void)
{
  s_mutex = xSemaphoreCreateMutex();
  configASSERT(s_mutex != NULL);

  lnd_pdm_config_t *tmp = malloc(sizeof(*tmp));
  configASSERT(tmp != NULL);
  char *json = nvs_load_json();
  if (json != NULL && parse(json, tmp))
  {
    ESP_LOGI(TAG, "PDM config from NVS: %s, base 0x%X", tmp->enabled ? "on" : "off", tmp->base_id);
  }
  else
  {
    if (json != NULL)
    {
      ESP_LOGW(TAG, "stored PDM config is broken, using the defaults");
    }
    default_config(tmp);
  }
  free(json);
  set_current(tmp);
  free(tmp);
}

uint32_t lnd_pdm_generation(void)
{
  return s_generation;
}

void lnd_pdm_get_config(lnd_pdm_config_t *out)
{
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  *out = s_cfg;
  xSemaphoreGive(s_mutex);
}

esp_err_t lnd_pdm_apply_json(const char *json)
{
  size_t len = json ? strlen(json) : 0;
  if (len == 0 || len > LND_PDM_JSON_MAX)
  {
    return ESP_ERR_INVALID_ARG;
  }
  lnd_pdm_config_t *c = malloc(sizeof(*c));
  if (c == NULL)
  {
    return ESP_ERR_NO_MEM;
  }
  esp_err_t err = ESP_ERR_INVALID_ARG;
  if (parse(json, c))
  {
    err = nvs_save_json(json);
    if (err == ESP_OK)
    {
      set_current(c);
      drop_state();  // another base ID - the old frames say nothing about it
      ESP_LOGI(TAG, "PDM config applied: %s, base 0x%X", c->enabled ? "on" : "off", c->base_id);
    }
  }
  free(c);
  return err;
}

char *lnd_pdm_json_dup(void)
{
  char *json = nvs_load_json();
  if (json == NULL)
  {
    lnd_pdm_config_t c;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    c = s_cfg;
    xSemaphoreGive(s_mutex);
    json = config_json_dup(&c);
  }
  return json;
}

esp_err_t lnd_pdm_reset(void)
{
  nvs_handle_t h;
  esp_err_t err = nvs_open(LND_CONFIG_NVS_NAMESPACE, NVS_READWRITE, &h);
  if (err != ESP_OK)
  {
    return err;
  }
  err = nvs_erase_key(h, LND_PDM_NVS_KEY);
  if (err == ESP_ERR_NVS_NOT_FOUND)
  {
    err = ESP_OK;
  }
  if (err == ESP_OK)
  {
    err = nvs_commit(h);
  }
  nvs_close(h);
  if (err == ESP_OK)
  {
    lnd_pdm_config_t c;
    default_config(&c);
    set_current(&c);
    drop_state();
  }
  return err;
}

// ---------------------------------------------------------------------------
// Runtime state
// ---------------------------------------------------------------------------
static struct {
  int64_t last_ms;  // 0 - nothing came yet
  bool on;
  uint8_t mode, error;
  uint16_t current_ma;
} s_ch[LND_PDM_CHANNELS];

static struct {
  int64_t last_ms;
  uint16_t batt_mv, fault_mask;
  int16_t a_sense;
  int8_t mcu_temp, ext_temp;
} s_sys;

static int64_t now_ms(void)
{
  return esp_timer_get_time() / 1000;
}

// ---------------------------------------------------------------------------
// Commands: the queue (the logic is at the bottom of the file)
// ---------------------------------------------------------------------------
// Per channel: a wish waiting for its control frame(s). The PDM applies only a change of
// the bit against the previous control frame, so "on" goes as "0, a pause, 1" whenever a
// plain "1" could repeat the last sent bit (a tripped protection would stay latched).
static struct {
  uint8_t pending;   // 0 - nothing; 1 - send "value" now; 2 - "0" sent, "1" after due_ms
  bool value;        // the final state the wish wants
  bool last_sent;    // the bit of the last control frame the dash sent
  bool sent_known;   // last_sent means something (a frame was sent since the config change)
  int64_t due_ms;    // phase 2: when the "1" may go
} s_cmd[LND_PDM_CHANNELS];

// Forgets the frames and the pending commands (a new configuration, a reset).
static void drop_state(void)
{
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  memset(&s_ch, 0, sizeof(s_ch));
  memset(&s_sys, 0, sizeof(s_sys));
  memset(&s_cmd, 0, sizeof(s_cmd));
  xSemaphoreGive(s_mutex);
}

void lnd_pdm_rx(uint32_t id, const uint8_t *data, uint8_t len)
{
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  const uint32_t base = s_cfg.base_id;
  if (s_cfg.enabled && id == base && len >= 8)
  {
    s_sys.batt_mv = ((uint16_t)data[0] << 8) | data[1];
    s_sys.a_sense = (int16_t)(((uint16_t)data[2] << 8) | data[3]);
    s_sys.mcu_temp = (int8_t)data[4];
    s_sys.ext_temp = (int8_t)data[5];
    s_sys.fault_mask = ((uint16_t)data[6] << 8) | data[7];
    s_sys.last_ms = now_ms();
  }
  else if (s_cfg.enabled && id > base && id <= base + LND_PDM_CHANNELS && len >= 3)
  {
    const int i = (int)(id - base) - 1;
    const uint8_t flags = data[0];
    s_ch[i].on = (flags & 0x01) != 0;
    s_ch[i].mode = (flags >> 2) & 0x03;
    s_ch[i].error = (flags >> 4) & 0x03;
    s_ch[i].current_ma = ((uint16_t)data[1] << 8) | data[2];
    s_ch[i].last_ms = now_ms();
  }
  xSemaphoreGive(s_mutex);
}

void lnd_pdm_get_channel(int ch, lnd_pdm_channel_t *out)
{
  memset(out, 0, sizeof(*out));
  if (ch < 1 || ch > LND_PDM_CHANNELS)
  {
    return;
  }
  const int64_t now = now_ms();
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  const int i = ch - 1;
  if (s_cfg.enabled && s_ch[i].last_ms != 0 && now - s_ch[i].last_ms <= (int64_t)s_cfg.timeout_ms)
  {
    out->valid = true;
    out->on = s_ch[i].on;
    out->mode = s_ch[i].mode;
    out->error = s_ch[i].error;
    out->current_a = (float)s_ch[i].current_ma / 1000.0f;
    out->age_ms = (uint32_t)(now - s_ch[i].last_ms);
  }
  xSemaphoreGive(s_mutex);
}

void lnd_pdm_get_sys(lnd_pdm_sys_t *out)
{
  memset(out, 0, sizeof(*out));
  const int64_t now = now_ms();
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  if (s_cfg.enabled && s_sys.last_ms != 0 && now - s_sys.last_ms <= (int64_t)s_cfg.timeout_ms)
  {
    out->valid = true;
    out->batt_v = (float)s_sys.batt_mv / 1000.0f;
    out->a_sense = s_sys.a_sense;
    out->mcu_temp = s_sys.mcu_temp;
    out->ext_temp = s_sys.ext_temp;
    out->fault_mask = s_sys.fault_mask;
    out->age_ms = (uint32_t)(now - s_sys.last_ms);
  }
  xSemaphoreGive(s_mutex);
}

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------
void lnd_pdm_set(int ch, bool on)
{
  if (ch < 1 || ch > LND_PDM_CHANNELS)
  {
    return;
  }
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  if (s_cfg.enabled)
  {
    s_cmd[ch - 1].pending = 1;
    s_cmd[ch - 1].value = on;
  }
  xSemaphoreGive(s_mutex);
}

bool lnd_pdm_toggle(int ch)
{
  lnd_pdm_channel_t st;
  lnd_pdm_get_channel(ch, &st);
  bool on;
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  const int i = ch - 1;
  if (ch >= 1 && ch <= LND_PDM_CHANNELS && s_cmd[i].pending != 0)
  {
    on = !s_cmd[i].value;  // a wish is already queued: flip it
  }
  else
  {
    // By the reported state: off (or no data) -> on; on or blinking -> off. A fault reports the
    // wish (often still "on") while the output is physically off, so an error means "retry": the
    // tap turns the channel on and the reset sequence (0, then 1) clears the protection latch.
    on = !st.valid || st.error != 0 || st.mode == 0;
  }
  xSemaphoreGive(s_mutex);
  lnd_pdm_set(ch, on);
  return on;
}

bool lnd_pdm_next_tx(int64_t now_ms_arg, uint16_t *mask, uint16_t *value)
{
  bool take = false;
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  if (s_cfg.enabled)
  {
    for (int i = 0; i < LND_PDM_CHANNELS && !take; i++)
    {
      if (s_cmd[i].pending == 1)
      {
        const bool reset_first = s_cmd[i].value && (!s_cmd[i].sent_known || s_cmd[i].last_sent);
        *mask = (uint16_t)(1u << i);
        *value = (reset_first || !s_cmd[i].value) ? 0 : (uint16_t)(1u << i);
        s_cmd[i].last_sent = (*value != 0);
        s_cmd[i].sent_known = true;
        if (reset_first)
        {
          s_cmd[i].pending = 2;
          s_cmd[i].due_ms = now_ms_arg + LND_PDM_CMD_GAP_MS;
        }
        else
        {
          s_cmd[i].pending = 0;
        }
        take = true;
      }
      else if (s_cmd[i].pending == 2 && now_ms_arg >= s_cmd[i].due_ms)
      {
        *mask = (uint16_t)(1u << i);
        *value = (uint16_t)(1u << i);
        s_cmd[i].last_sent = true;
        s_cmd[i].sent_known = true;
        s_cmd[i].pending = 0;
        take = true;
      }
    }
  }
  xSemaphoreGive(s_mutex);
  return take;
}
