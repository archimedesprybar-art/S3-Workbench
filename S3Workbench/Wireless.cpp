#include "Wireless.h"
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp32-hal-bt-mem.h>
#include <host/ble_gap.h>
#include <host/ble_hs.h>
#include <host/util/util.h>
#include <nimble/nimble_port.h>
#include <nimble/nimble_port_freertos.h>
#include <algorithm>
#include <atomic>

namespace {
enum Radio { Wifi, Ble, None };
constexpr size_t maxRows = 32;
struct Row {
  char name[33];
  int8_t rssi;
  uint8_t channel;
};
struct Report {
  Row rows[maxRows];
  size_t count;
  bool limited;
  uint32_t timestamp;
  const char* status;
  const char* error;
};

// The HTTP task owns results. The worker owns pending until the release store.
Report results[2]{}, pending{};
Radio busy = None;
uint32_t revision = 1;
std::atomic<bool> finished{false};

const char* scanWifi() {
  if (!WiFi.STA.begin(false)) return "Could not enable the Wi-Fi receiver.";
  wifi_scan_config_t config{};
  config.scan_type = WIFI_SCAN_TYPE_PASSIVE;
  config.scan_time.passive = 120;
  config.home_chan_dwell_time = 80;
  if (esp_wifi_scan_start(&config, true) != ESP_OK) return "Wi-Fi scan could not complete.";

  uint16_t total = 0;
  esp_err_t rc = esp_wifi_scan_get_ap_num(&total);
  pending.limited = total > maxRows;
  while (rc == ESP_OK && pending.count < total && pending.count < maxRows) {
    wifi_ap_record_t ap{};
    rc = esp_wifi_scan_get_ap_record(&ap);
    if (rc == ESP_OK) {
      Row& row = pending.rows[pending.count++];
      memcpy(row.name, ap.ssid, sizeof(row.name) - 1);
      row.rssi = ap.rssi;
      row.channel = ap.primary;
    }
  }
  esp_wifi_clear_ap_list();
  return rc == ESP_OK ? nullptr : "Could not read Wi-Fi scan results.";
}

// Only the GAP callback and the BLE worker access the current capture.
// The session number also disarms late callbacks after a timeout or reset.
portMUX_TYPE captureLock = portMUX_INITIALIZER_UNLOCKED;
uint32_t session = 0, nextSession = 0;
ble_addr_t addresses[maxRows]{};
bool ended;
int endReason;
bool hostStarted = false;

void onHostTask(void*) {
  nimble_port_run();
  nimble_port_freertos_deinit();
}

void onHostSync() { ble_hs_util_ensure_addr(0); }

void recordAdvertisement(const ble_gap_disc_desc& adv, uint32_t token) {
  Row row{};
  row.rssi = adv.rssi;
  // A complete local name is preferable to a shortened name. Ignore all
  // other advertising fields, including vendor payloads and service data.
  size_t i = 0;
  while (i < adv.length_data) {
    size_t length = adv.data[i++];
    if (!length || length > adv.length_data - i) break;
    uint8_t type = adv.data[i];
    if (type == 0x09 || (type == 0x08 && !row.name[0])) {
      size_t n = std::min(length - 1, sizeof(row.name) - 1);
      memcpy(row.name, adv.data + i + 1, n);
      row.name[n] = 0;
      if (type == 0x09) break;
    }
    i += length;
  }
  portENTER_CRITICAL(&captureLock);
  if (session == token && !ended) {
    size_t idx = 0;
    while (idx < pending.count && ble_addr_cmp(&addresses[idx], &adv.addr) != 0) ++idx;
    if (idx == maxRows) {
      pending.limited = true;
    } else if (idx == pending.count) {
      addresses[idx] = adv.addr;
      pending.rows[idx] = row;
      ++pending.count;
    } else {
      Row& previous = pending.rows[idx];
      if (row.name[0]) memcpy(previous.name, row.name, sizeof(row.name));
      if (previous.rssi == 127 || (row.rssi != 127 && row.rssi > previous.rssi)) previous.rssi = row.rssi;
    }
  }
  portEXIT_CRITICAL(&captureLock);
}

int onAdvertisement(ble_gap_event* event, void* context) {
  uint32_t token = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(context));
  if (event->type == BLE_GAP_EVENT_DISC) {
    recordAdvertisement(event->disc, token);
  } else if (event->type == BLE_GAP_EVENT_DISC_COMPLETE) {
    portENTER_CRITICAL(&captureLock);
    if (session == token) { ended = true; endReason = event->disc_complete.reason; }
    portEXIT_CRITICAL(&captureLock);
  }
  return 0;
}

const char* scanBle() {
  if (!hostStarted) {
    if (nimble_port_init() != ESP_OK) return "Could not start Bluetooth LE.";
    ble_hs_cfg.sync_cb = onHostSync;
    nimble_port_freertos_init(onHostTask);
    hostStarted = true;
  }
  uint32_t started = millis();
  while (!ble_hs_synced() && millis() - started < 4000) delay(20);
  uint8_t ownAddress;
  if (!ble_hs_synced() || ble_hs_id_infer_auto(0, &ownAddress)) return "Bluetooth LE is not ready.";

  if (++nextSession == 0) ++nextSession;
  portENTER_CRITICAL(&captureLock);
  session = nextSession;
  ended = false;
  endReason = 0;
  portEXIT_CRITICAL(&captureLock);
  ble_gap_disc_params params{};
  params.passive = 1;
  params.filter_duplicates = 1;
  params.itvl = 160;   // 100 ms
  params.window = 40;  // 25 ms
  // This discovery API listens for legacy advertisements on the 1M PHY.
  int rc = ble_gap_disc(ownAddress, 4000, &params, onAdvertisement,
                        reinterpret_cast<void*>(static_cast<uintptr_t>(nextSession)));
  bool done = false;
  started = millis();
  while (!rc && !done && millis() - started < 6500) {
    delay(25);
    portENTER_CRITICAL(&captureLock);
    done = ended;
    portEXIT_CRITICAL(&captureLock);
  }
  portENTER_CRITICAL(&captureLock);
  session = 0;
  int reason = endReason;
  memset(addresses, 0, sizeof(addresses));
  portEXIT_CRITICAL(&captureLock);
  if (rc) return "Bluetooth LE scan could not start.";
  if (!done) { ble_gap_disc_cancel(); return "Bluetooth LE scan timed out."; }
  return reason == 0 || reason == BLE_HS_ETIMEOUT || reason == BLE_HS_EDONE
      ? nullptr : "Bluetooth LE scan was interrupted.";
}

void scanWorker(void*) {
  pending.error = busy == Wifi ? scanWifi() : scanBle();
  if (pending.error) pending.count = 0;
  std::sort(pending.rows, pending.rows + pending.count, [](const Row& a, const Row& b) {
    return (a.rssi == 127 ? -128 : a.rssi) > (b.rssi == 127 ? -128 : b.rssi);
  });
  pending.timestamp = millis() / 1000;
  pending.status = pending.error ? "error" : "done";
  finished.store(true, std::memory_order_release);
  vTaskDelete(nullptr);
}

// SSIDs and advertisement names are arbitrary bytes. Preserve valid UTF-8;
// replace invalid sequences, control characters and truncated final codepoints.
void appendName(String& json, const char* name) {
  const uint8_t* p = reinterpret_cast<const uint8_t*>(name);
  json += '"';
  while (*p) {
    uint8_t c = *p;
    if (c < 128) {
      if (c == '"' || c == '\\') json += '\\';
      json += char(c >= 32 && c != 127 ? c : '?');
      ++p;
      continue;
    }
    size_t n = c >= 0xc2 && c <= 0xdf ? 2 : c >= 0xe0 && c <= 0xef ? 3 : c >= 0xf0 && c <= 0xf4 ? 4 : 0;
    bool valid = n && !(c == 0xe0 && p[1] < 0xa0) && !(c == 0xed && p[1] >= 0xa0) &&
                 !(c == 0xf0 && p[1] < 0x90) && !(c == 0xf4 && p[1] >= 0x90);
    for (size_t i = 1; valid && i < n; ++i) valid = (p[i] & 0xc0) == 0x80;
    if (valid) { json.concat(reinterpret_cast<const char*>(p), n); p += n; }
    else { json += '?'; ++p; }
  }
  json += '"';
}

void appendReport(String& json, Radio kind) {
  const Report& r = results[kind];
  json += "{\"status\":\"";
  json += busy == kind ? "scanning" : r.status ? r.status : "idle";
  json += "\",\"time\":" + String(r.timestamp) + ",\"limited\":" + (r.limited ? "true" : "false");
  json += ",\"error\":";
  appendName(json, r.error ? r.error : "");
  json += ",\"rows\":[";
  for (size_t i = 0; i < r.count; ++i) {
    if (i) json += ',';
    const Row& row = r.rows[i];
    json += "{\"name\":";
    appendName(json, row.name);
    json += ",\"rssi\":";
    json += row.rssi == 127 ? String("null") : String(int(row.rssi));
    if (kind == Wifi) json += ",\"channel\":" + String(row.channel);
    json += '}';
  }
  json += "]}";
}
}  // namespace

void pollWirelessScan() {
  if (!finished.exchange(false, std::memory_order_acquire)) return;
  results[busy] = pending;
  busy = None;
  ++revision;
}

uint32_t wirelessRevision() { return revision; }

int startWirelessScan(const String& kind, const char*& error) {
  pollWirelessScan();
  if (kind != "wifi" && kind != "ble") { error = "Unknown radio."; return 400; }
  if (busy != None) { error = "A wireless scan is already running."; return 409; }
  busy = kind == "wifi" ? Wifi : Ble;
  pending = {};
  if (xTaskCreate(scanWorker, "radio-survey", 6144, nullptr, 1, nullptr) != pdPASS) {
    busy = None;
    error = "Insufficient memory to start a wireless scan.";
    return 503;
  }
  results[busy] = {};
  ++revision;
  return 200;
}

String wirelessSnapshot() {
  String json;
  json.reserve(256 + (results[Wifi].count + results[Ble].count) * 75);
  json = "{\"revision\":" + String(revision) + ",\"wifi\":";
  appendReport(json, Wifi);
  json += ",\"ble\":";
  appendReport(json, Ble);
  return json + '}';
}
