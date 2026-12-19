#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "layout.h"
#include "settings.h"

#ifdef __cplusplus
extern "C" {
#endif

// Display units. The signals keep the base unit (the log and the CAN table too); only what is
// shown is converted, per signal (lnd_signal_def_t.units: "pressure" / "temp" / "speed" in the
// signal table) and by the settings (display.baro, display.boost, display.temp, display.speed):
//   PRESSURE_ABS    absolute pressure: kPa or inHg
//   PRESSURE_BOOST  the signal is the absolute MAP: it is shown against the atmosphere
//                   (LND_ATMOSPHERE_KPA), in bar, or in psi with the vacuum (below the
//                   atmosphere) in inHg and negative, as on a boost / vacuum gauge
//   TEMP            the value is °C: shown as is, or as °F
//   SPEED           the value is km/h: shown as is, or as mph
// The decimals and the unit come from here; the widget's "div" and "unit" do not apply to such a
// signal (for temperatures and speeds the decimals are the signal's own).

#define LND_ATMOSPHERE_KPA 101.325f

typedef struct {
  float value;          // what to show
  const char *unit;     // static string
  uint8_t decimals;
} lnd_shown_t;

// Converts a signal value (sig_decimals - the decimals of the signal, used by the conversions that
// keep them). Returns false when nothing applies (kind NONE): out is not touched.
bool lnd_units_convert(lnd_unit_kind_t kind, const lnd_display_settings_t *u, float value, uint8_t sig_decimals,
                       lnd_shown_t *out);

// The settings have changed in the way that needs the screen built again.
bool lnd_units_differ(const lnd_display_settings_t *a, const lnd_display_settings_t *b);

#ifdef __cplusplus
} /*extern "C"*/
#endif
