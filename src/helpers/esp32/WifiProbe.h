#pragma once
// #1918 (Epic W #1891): measures what Wi-Fi costs in internal RAM beside BLE on
// the GUI boards. Diag images only (OFFBAND_WIFI_PROBE). The script is in
// WifiProbePlan.h. Each step's reading goes to the serial capture as a
// [wifiprobe] line.

#include <stdint.h>

namespace offband {

// Call every loop pass. Does nothing until `start_after_ms` of uptime, then runs
// one step every few seconds until the script is done. `may_reboot` says nothing
// is half-written: images built with OFFBAND_WIFI_PROBE_FLOOR reboot between levels.
void wifiProbeTick(uint32_t now_ms, bool may_reboot);

}  // namespace offband
