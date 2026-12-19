#include "units.h"

#define KPA_TO_PSI 0.1450377f
#define KPA_TO_INHG 0.2952999f
#define KMH_TO_MPH  0.6213712f

bool lnd_units_convert(lnd_unit_kind_t kind, const lnd_display_settings_t *u, float value, uint8_t sig_decimals,
                       lnd_shown_t *out)
{
  switch (kind)
  {
    case LND_UNIT_PRESSURE_ABS:
      if (u->baro == LND_BARO_INHG)
      {
        *out = (lnd_shown_t){value * KPA_TO_INHG, "inHg", 2};
      }
      else
      {
        *out = (lnd_shown_t){value, "kPa", 0};
      }
      return true;
    case LND_UNIT_PRESSURE_BOOST:
    {
      const float gauge = value - LND_ATMOSPHERE_KPA;
      if (u->boost == LND_BOOST_PSI)
      {
        *out = gauge >= 0.0f ? (lnd_shown_t){gauge * KPA_TO_PSI, "psi", 1} : (lnd_shown_t){gauge * KPA_TO_INHG, "inHg", 1};
      }
      else
      {
        *out = (lnd_shown_t){gauge / 100.0f, "bar", 2};
      }
      return true;
    }
    case LND_UNIT_TEMP:
      *out = u->temp == LND_TEMP_F ? (lnd_shown_t){value * 1.8f + 32.0f, "°F", sig_decimals}
                                   : (lnd_shown_t){value, "°C", sig_decimals};
      return true;
    case LND_UNIT_SPEED:
      *out = u->speed == LND_SPEED_MPH ? (lnd_shown_t){value * KMH_TO_MPH, "mph", sig_decimals}
                                       : (lnd_shown_t){value, "km/h", sig_decimals};
      return true;
    default:
      return false;
  }
}

bool lnd_units_differ(const lnd_display_settings_t *a, const lnd_display_settings_t *b)
{
  return a->baro != b->baro || a->boost != b->boost || a->temp != b->temp || a->speed != b->speed;
}
