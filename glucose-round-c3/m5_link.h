#pragma once
// Bluetooth link to the Zukka app (built on xDrip4iOS), which sees this display as an
// "M5Stack". Same protocol as JohanDegraeve/M5_NightscoutMon (the M5Stack side) and
// xdripswift's M5StackBluetoothTransmitter (the phone side):
//   one service AF6E5F78-706A-43FB-B1F4-C27D7D5C762F, one characteristic
//   6D810E9F-0983-4030-BDA7-C7C9A6A19C1C (phone writes without response, display notifies).
//   Every message: opcode, packet number (from 1), number of packets, then up to 17 bytes of text.
// Also here: the clock (set from the phone, no internet needed) and saving the reading
// history to flash so a restart doesn't wipe the graph.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <sys/time.h>
#include <vector>

#include <esp_bt.h>

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"
#include "esphome/components/esp32_ble_server/ble_characteristic.h"
#include "glucose_history.h"

namespace m5link {

// Hand Bluetooth's reserved memory back to the rest of the firmware, for a start-up where
// Bluetooth won't be used (round Wi-Fi display in LibreLinkUp/Nightscout mode). Bluetooth
// can't be switched on again until the next restart.
inline void release_bt_memory() {
  const esp_err_t err = esp_bt_mem_release(ESP_BT_MODE_BTDM);
  ESP_LOGI("m5", "Bluetooth not used: memory %s", err == ESP_OK ? "handed back" : esp_err_to_name(err));
}

// Opcodes, display -> phone
static constexpr uint8_t RX_PASSWORD = 0x0E;        // here is your new password
static constexpr uint8_t RX_AUTH_OK = 0x0B;
static constexpr uint8_t RX_AUTH_FAIL = 0x0C;
static constexpr uint8_t RX_RESET_NEEDED = 0x0F;    // a password was already given out since power-up
static constexpr uint8_t RX_ASK_TIME = 0x11;        // please send the time
static constexpr uint8_t RX_ASK_SETTINGS = 0x16;    // please send all settings (units etc.)

// Opcodes, phone -> display
static constexpr uint8_t TX_UNITS = 0x03;           // "true" = mg/dL, "false" = mmol/L
static constexpr uint8_t TX_ASK_PASSWORD = 0x09;    // phone has no password yet
static constexpr uint8_t TX_AUTHENTICATE = 0x0A;    // opcode + saved password (no packet header)
static constexpr uint8_t TX_READING = 0x10;         // "<mg/dL> <unix time UTC>"
static constexpr uint8_t TX_LOCAL_TIME = 0x12;      // local time in seconds (UTC + offset)
static constexpr uint8_t TX_TREND = 0x13;           // slope name, sent just before each reading
static constexpr uint8_t TX_UTC_OFFSET = 0x14;      // local time minus UTC, in seconds

// Send one message, split into 20-byte packets if needed
inline void send(esphome::esp32_ble_server::BLECharacteristic *c, uint8_t op, const std::string &text = "") {
  if (c == nullptr)
    return;
  const size_t per = 17;
  const size_t n = text.empty() ? 1 : (text.size() + per - 1) / per;
  for (size_t i = 0; i < n; i++) {
    const size_t from = i * per;
    const size_t len = text.empty() ? 0 : std::min(per, text.size() - from);
    std::vector<uint8_t> p{op, (uint8_t) (i + 1), (uint8_t) n};
    p.insert(p.end(), text.begin() + from, text.begin() + from + len);
    c->set_value(std::move(p));
    c->notify();
  }
}

// Text part of a received packet (after opcode, packet number and packet count)
inline std::string text(const std::vector<uint8_t> &x) {
  if (x.size() <= 3)
    return std::string();
  std::string s((const char *) x.data() + 3, x.size() - 3);
  while (!s.empty() && (s.back() == '\0' || s.back() == ' '))
    s.pop_back();
  return s;
}

// Random 10-character password, same alphabet as the M5Stack firmware
inline std::string new_password() {
  static const char letters[] = "abcdefghijklmnopqrstuvwxyz0123456789";
  std::string pw;
  for (int i = 0; i < 10; i++)
    pw += letters[esphome::random_uint32() % 36];
  return pw;
}

// xDrip slope name -> the display's trend arrow (1 down .. 3 flat .. 5 up, 0 none)
inline int trend(const std::string &d) {
  if (d == "DoubleUp" || d == "SingleUp")
    return 5;
  if (d == "FortyFiveUp")
    return 4;
  if (d == "Flat")
    return 3;
  if (d == "FortyFiveDown")
    return 2;
  if (d == "SingleDown" || d == "DoubleDown")
    return 1;
  return 0;  // "NONE", "NOT COMPUTABLE"
}

// ---- Clock: no internet, so the phone sets it. After a power cut it's unknown until the
//      phone reconnects (the ESP32 has no battery-backed clock). ----
inline bool clock_ok() { return ::time(nullptr) > 1600000000; }
inline int64_t now() { return clock_ok() ? (int64_t) ::time(nullptr) : 0; }
inline void set_clock(int64_t utc) {
  if (utc < 1600000000LL)
    return;
  const int64_t before = (int64_t) ::time(nullptr);
  struct timeval tv {};
  tv.tv_sec = (time_t) utc;
  tv.tv_usec = 0;
  settimeofday(&tv, nullptr);
  if (before < 1600000000LL || llabs(before - utc) > 30)
    ESP_LOGI("clock", "Clock set from phone (was %s by %lld s)", before < 1600000000LL ? "unknown" : "off",
             before < 1600000000LL ? 0LL : (long long) (utc - before));
}

}  // namespace m5link

// ---- Reading history saved to flash. Default: the last 6 h 15 min, at most 420 readings
//      (7 h of one-minute readings), as on the round display. The 4" display calls
//      configure() first to keep 24 h. Loaded at start-up, saved every 5 min.
//      Stored as: count (2 bytes), then count x (Unix time 4 bytes, mg/dL 2 bytes). ----
namespace gstore {

struct __attribute__((packed)) Rec {
  uint32_t t;   // Unix time (UTC)
  uint16_t mg;  // mg/dL
};
struct Cfg {
  uint16_t max{420};
  uint32_t keep_s{6 * 3600 + 900};
};
inline Cfg &cfg() {
  static Cfg c;
  return c;
}
// Optional, before the first load()/save(): how many readings and how far back to keep
inline void configure(uint16_t max, uint32_t keep_s) {
  cfg().max = max;
  cfg().keep_s = keep_s;
}
inline size_t blob_len() { return 2 + (size_t) cfg().max * sizeof(Rec); }

inline esphome::ESPPreferenceObject &pref() {
  // The default size keeps the round display's original key, so its saved readings still load
  const uint32_t key = cfg().max == 420 ? 0x6E1C0B57UL : (0x6E1C0B57UL ^ ((uint32_t) cfg().max << 16));
  static esphome::ESPPreferenceObject p = esphome::global_preferences->make_preference(blob_len(), key, true);
  return p;
}
inline std::vector<uint8_t> &buf() {
  static std::vector<uint8_t> b;
  return b;
}

inline void load() {
  auto &b = buf();
  b.assign(blob_len(), 0);
  if (!pref().load(b.data(), b.size()))
    return;
  uint16_t n = 0;
  memcpy(&n, b.data(), 2);
  if (n > cfg().max)
    return;
  for (uint16_t i = 0; i < n; i++) {
    Rec r;
    memcpy(&r, b.data() + 2 + i * sizeof(Rec), sizeof(Rec));
    ghist::add(r.t, r.mg);
  }
  std::vector<uint8_t>().swap(b);  // give the 9 KB back (memory is tight on the ESP32-C3)
}

inline void save(int64_t now) {
  auto &b = buf();
  b.assign(blob_len(), 0);
  const auto &v = ghist::pts();
  const int64_t from = now - cfg().keep_s;
  size_t start = v.size();
  while (start > 0 && (int64_t) v[start - 1].t >= from && v.size() - start < cfg().max)
    start--;
  uint16_t n = 0;
  for (size_t i = start; i < v.size(); i++, n++) {
    const Rec r{v[i].t, v[i].mg};
    memcpy(b.data() + 2 + n * sizeof(Rec), &r, sizeof(Rec));
  }
  memcpy(b.data(), &n, 2);
  pref().save(b.data(), b.size());
  std::vector<uint8_t>().swap(b);
}

}  // namespace gstore
