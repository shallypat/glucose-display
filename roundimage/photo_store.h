#pragma once
// Photos kept in the display's own flash, and the rotation they're shown in.
// - The "photos" area reserved in the YAML is split into 32 KB slots, one photo per slot. Each
//   photo is a 240x240 JPEG, already cropped and shrunk by the phone or computer that added it.
// - A slot's header is written last, so a photo that was only half sent never shows up.
// - The order and the settings (seconds, shuffle, brightness) are kept with the other settings.
// - Photos are added, removed and reordered from the web server's task; the main loop shows them.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <esp_partition.h>
#include <esp_random.h>
#include <esp_rom_crc.h>
#include <rom/tjpgd.h>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"
#include "esphome/components/display/display.h"

namespace photos {

static const char *const TAG = "photos";
static constexpr int SIZE = 240;                // pixels, both ways
static constexpr uint32_t SLOT = 32 * 1024;     // flash per photo
static constexpr uint32_t MAGIC = 0x32544850;   // "PHT2"
static constexpr uint8_t MAX_SLOTS = 64;
static constexpr uint32_t MIN_SECS = 3, MAX_SECS = 24 * 3600;

struct Header {
  uint32_t magic;
  uint32_t len;
  uint32_t crc;
  uint32_t id;  // goes up by one with every photo added
};
static constexpr uint32_t MAX_JPEG = SLOT - sizeof(Header);

// Saved with the display's other settings
struct Saved {
  uint32_t secs;
  uint8_t shuffle;
  uint8_t bright;  // %, 10-100
  uint8_t count;
  uint8_t order[MAX_SLOTS];  // slot numbers, in the order they're shown
} __attribute__((packed));

struct State {
  std::recursive_mutex lock;
  const esp_partition_t *part = nullptr;
  const uint8_t *map = nullptr;
  uint8_t slots = 0;
  uint32_t next_id = 1;
  Saved cfg{};
  bool dirty = false;     // settings to be saved by the main loop
  bool changed = false;   // brightness changed: redraw the photo on screen
  uint32_t show_id = 0;   // "show this one now" from the page
  uint32_t current = 0;   // id of the photo on screen (0 = none)
  // Upload in progress (one at a time: the web server has a single task)
  int up_slot = -1;
  uint32_t up_len = 0, up_crc = 0;
  const char *up_error = nullptr;
};
inline State &st() {
  static State s;
  return s;
}

inline Header header(uint8_t slot) {
  Header h;
  memcpy(&h, st().map + slot * SLOT, sizeof(h));
  return h;
}
inline bool used(uint8_t slot) {
  if (st().map == nullptr || slot >= st().slots)
    return false;
  const Header h = header(slot);
  return h.magic == MAGIC && h.len > 0 && h.len <= MAX_JPEG;
}
inline const uint8_t *jpeg(uint8_t slot) { return st().map + slot * SLOT + sizeof(Header); }

inline esphome::ESPPreferenceObject &pref() {
  static esphome::ESPPreferenceObject p =
      esphome::global_preferences->make_preference<Saved>(0x50484F54UL /* "PHOT" */, true);
  return p;
}

// Call once from on_boot
inline void begin(uint32_t default_secs) {
  auto &s = st();
  std::lock_guard<std::recursive_mutex> g(s.lock);
  s.cfg = Saved{};
  s.cfg.secs = default_secs;
  s.cfg.bright = 100;
  s.part = esp_partition_find_first(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, "photos");
  if (s.part == nullptr) {
    ESP_LOGE(TAG, "No photo storage on this board: flash it once over USB (an update can't add it)");
    return;
  }
  esp_partition_mmap_handle_t handle;
  const void *ptr = nullptr;
  const esp_err_t err = esp_partition_mmap(s.part, 0, s.part->size, ESP_PARTITION_MMAP_DATA, &ptr, &handle);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Can't open the photo storage: %s", esp_err_to_name(err));
    return;
  }
  s.map = (const uint8_t *) ptr;
  s.slots = (uint8_t) std::min<uint32_t>(s.part->size / SLOT, MAX_SLOTS);

  Saved in{};
  if (pref().load(&in) && in.count <= MAX_SLOTS) {
    if (in.secs >= MIN_SECS && in.secs <= MAX_SECS) s.cfg.secs = in.secs;
    if (in.bright >= 10 && in.bright <= 100) s.cfg.bright = in.bright;
    s.cfg.shuffle = in.shuffle ? 1 : 0;
  } else {
    in.count = 0;
  }
  // Saved order first, then any photo that isn't in it (added just before a power cut), oldest first
  bool seen[MAX_SLOTS] = {};
  auto add = [&](uint8_t slot) {
    if (slot < s.slots && !seen[slot] && used(slot)) {
      seen[slot] = true;
      s.cfg.order[s.cfg.count++] = slot;
    }
  };
  for (uint8_t i = 0; i < in.count; i++) add(in.order[i]);
  std::vector<std::pair<uint32_t, uint8_t>> rest;
  for (uint8_t i = 0; i < s.slots; i++) {
    if (!used(i)) continue;
    const uint32_t id = header(i).id;
    if (id >= s.next_id) s.next_id = id + 1;
    if (!seen[i]) rest.push_back({id, i});
  }
  std::sort(rest.begin(), rest.end());
  for (const auto &r : rest) add(r.second);
  ESP_LOGI(TAG, "%u photos, room for %u", s.cfg.count, s.slots);
}

inline uint8_t count() {
  std::lock_guard<std::recursive_mutex> g(st().lock);
  return st().cfg.count;
}
inline bool ready() { return st().map != nullptr; }

// Slot holding a photo id, or -1
inline int find(uint32_t id) {
  auto &s = st();
  for (uint8_t i = 0; i < s.cfg.count; i++)
    if (header(s.cfg.order[i]).id == id) return s.cfg.order[i];
  return -1;
}

inline int find_locked(uint32_t id) {
  std::lock_guard<std::recursive_mutex> g(st().lock);
  return find(id);
}

// ---------------------------------------------------------------- JPEG decoder
// Uses the small decoder built into the ESP32's ROM (baseline JPEGs, which is what browsers make)
struct Job {
  const uint8_t *data;
  uint32_t len, pos;
  esphome::display::Display *out;
  const uint8_t *lut;       // brightness
  uint16_t block[16 * 16];  // one decoded block, in the screen's own format
};
static constexpr size_t WORK = 3100;

inline UINT jpeg_in_(JDEC *jd, BYTE *buf, UINT n) {
  auto *j = (Job *) jd->device;
  n = std::min<uint32_t>(n, j->len - j->pos);
  if (buf != nullptr) memcpy(buf, j->data + j->pos, n);
  j->pos += n;
  return n;
}
inline UINT jpeg_out_(JDEC *jd, void *bitmap, JRECT *r) {
  auto *j = (Job *) jd->device;
  const int w = r->right - r->left + 1, h = r->bottom - r->top + 1;
  if (w > 16 || h > 16) return 0;
  const uint8_t *p = (const uint8_t *) bitmap;
  for (int i = 0; i < w * h; i++, p += 3) {
    const uint8_t cr = j->lut[p[0]], cg = j->lut[p[1]], cb = j->lut[p[2]];
    const uint16_t v = (uint16_t) ((cr & 0xF8) << 8 | (cg & 0xFC) << 3 | cb >> 3);
    j->block[i] = (uint16_t) (v >> 8 | v << 8);  // big-endian, as the screen wants it
  }
  j->out->draw_pixels_at(r->left, r->top, w, h, (const uint8_t *) j->block, esphome::display::COLOR_BITNESS_565, true);
  return 1;
}

// Is this a JPEG the display can show? Returns nullptr if so, otherwise what's wrong.
inline const char *check_jpeg(const uint8_t *data, uint32_t len) {
  std::vector<uint8_t> work(WORK);
  std::vector<uint8_t> mem(sizeof(Job));
  Job *j = (Job *) mem.data();
  j->data = data;
  j->len = len;
  j->pos = 0;
  JDEC jd;
  const JRESULT r = jd_prepare(&jd, jpeg_in_, work.data(), WORK, j);
  if (r != JDR_OK) {
    ESP_LOGW(TAG, "Photo not accepted: decoder code %d", (int) r);
    return "That picture couldn't be read";
  }
  if (jd.width != SIZE || jd.height != SIZE) return "Wrong picture size";
  return nullptr;
}

// Main loop: draw a photo straight to the screen (not from inside the display's lambda)
inline bool draw(esphome::display::Display *out, uint32_t id) {
  auto &s = st();
  std::lock_guard<std::recursive_mutex> g(s.lock);
  const int slot = find(id);
  if (slot < 0) return false;
  // Kept for good: allocating 3.7 KB for every photo would only break memory up
  static uint8_t work[WORK] __attribute__((aligned(4)));
  static Job job;
  static uint8_t lut[256];
  static int lut_for = -1;
  if (lut_for != s.cfg.bright) {
    lut_for = s.cfg.bright;
    // The backlight can't be dimmed, so the colours are, following the % (gamma 2.2)
    const float f = powf(lut_for / 100.0f, 1.0f / 2.2f);
    for (int i = 0; i < 256; i++) lut[i] = (uint8_t) lroundf(i * f);
  }
  const uint32_t t0 = esphome::millis();
  job.data = jpeg((uint8_t) slot);
  job.len = header((uint8_t) slot).len;
  job.pos = 0;
  job.out = out;
  job.lut = lut;
  JDEC jd;
  JRESULT r = jd_prepare(&jd, jpeg_in_, work, WORK, &job);
  if (r == JDR_OK && (jd.width != SIZE || jd.height != SIZE)) r = JDR_FMT2;
  if (r == JDR_OK) r = jd_decomp(&jd, jpeg_out_, 0);
  if (r != JDR_OK) {
    ESP_LOGW(TAG, "Photo %u can't be shown (decoder code %d)", (unsigned) id, (int) r);
    return false;
  }
  ESP_LOGD(TAG, "Photo %u drawn in %u ms", (unsigned) id, (unsigned) (esphome::millis() - t0));
  return true;
}

// ---------------------------------------------------------------- rotation (main loop)
// Decides which photo should be on screen. Returns true when it has changed.
inline bool step() {
  auto &s = st();
  std::lock_guard<std::recursive_mutex> g(s.lock);
  static uint32_t since = 0;
  static std::vector<uint32_t> bag;  // shuffle: every photo once before any repeats
  const uint8_t n = s.cfg.count;
  if (n == 0) {
    const bool was = s.current != 0;
    s.current = 0;
    bag.clear();
    return was;
  }
  const uint32_t now = esphome::millis();
  // Asked for on the page
  if (s.show_id != 0) {
    const uint32_t id = s.show_id;
    s.show_id = 0;
    if (find(id) >= 0) {
      const bool diff = id != s.current;
      s.current = id;
      since = now;
      return diff;
    }
  }
  static uint8_t last_pos = 0;
  int pos = -1;
  for (uint8_t i = 0; i < n; i++)
    if (header(s.cfg.order[i]).id == s.current) pos = i;
  if (pos >= 0) {
    last_pos = (uint8_t) pos;
    if (now - since < s.cfg.secs * 1000UL) return false;
  }
  since = now;
  if (n == 1) {
    const uint32_t id = header(s.cfg.order[0]).id;
    const bool diff = id != s.current;
    s.current = id;
    return diff;
  }
  uint32_t next = 0;
  if (s.cfg.shuffle) {
    while (next == 0) {
      while (!bag.empty() && next == 0) {
        const uint32_t id = bag.back();
        bag.pop_back();
        if (id != s.current && find(id) >= 0) next = id;
      }
      if (next == 0) {
        for (uint8_t i = 0; i < n; i++) bag.push_back(header(s.cfg.order[i]).id);
        for (size_t i = bag.size() - 1; i > 0; i--) std::swap(bag[i], bag[esp_random() % (i + 1)]);
      }
    }
  } else {
    // Photo on screen was removed: carry on from where it was
    const uint8_t p = pos >= 0 ? (uint8_t) ((pos + 1) % n) : (s.current == 0 ? 0 : (uint8_t) (last_pos % n));
    next = header(s.cfg.order[p]).id;
  }
  s.current = next;
  return true;
}
inline uint32_t current() {
  std::lock_guard<std::recursive_mutex> g(st().lock);
  return st().current;
}
// Brightness changed on the page since the last call
inline bool take_changed() {
  std::lock_guard<std::recursive_mutex> g(st().lock);
  const bool c = st().changed;
  st().changed = false;
  return c;
}
// Main loop: write changed settings to flash
inline void save_if_needed() {
  Saved copy;
  {
    std::lock_guard<std::recursive_mutex> g(st().lock);
    if (!st().dirty) return;
    st().dirty = false;
    copy = st().cfg;
  }
  pref().save(&copy);
  esphome::global_preferences->sync();
}

// ---------------------------------------------------------------- changes from the page (web server task)
inline bool erase_slot_(uint8_t slot) {
  return esp_partition_erase_range(st().part, slot * SLOT, SLOT) == ESP_OK;
}

// First part of an upload: check it and make a slot ready
inline void upload_begin(uint32_t total) {
  auto &s = st();
  s.up_slot = -1;
  s.up_len = total;
  s.up_crc = 0;
  s.up_error = nullptr;
  if (!ready()) {
    s.up_error = "This display has no photo storage - flash it once over USB";
    return;
  }
  if (total == 0 || total > MAX_JPEG) {
    s.up_error = "That picture is too big";
    return;
  }
  std::lock_guard<std::recursive_mutex> g(s.lock);
  for (uint8_t i = 0; i < s.slots; i++) {
    if (used(i)) continue;
    if (!erase_slot_(i)) {
      s.up_error = "Couldn't save to the display's memory";
      return;
    }
    s.up_slot = i;
    return;
  }
  s.up_error = "The display is full - remove a photo first";
}
inline void upload_data(const uint8_t *data, size_t len, size_t index) {
  auto &s = st();
  if (s.up_slot < 0 || s.up_error != nullptr || index + len > s.up_len) return;
  std::lock_guard<std::recursive_mutex> g(s.lock);
  if (esp_partition_write(s.part, s.up_slot * SLOT + sizeof(Header) + index, data, len) != ESP_OK) {
    s.up_error = "Couldn't save to the display's memory";
    return;
  }
  s.up_crc = esp_rom_crc32_le(s.up_crc, data, len);
}
// All received: check it, then add it to the end of the rotation. Returns nullptr or the problem.
inline const char *upload_end(uint32_t &id) {
  auto &s = st();
  const int slot = s.up_slot;
  s.up_slot = -1;
  if (s.up_error != nullptr) return s.up_error;
  if (slot < 0) return "Nothing was sent";
  std::lock_guard<std::recursive_mutex> g(s.lock);
  const char *err = nullptr;
  if (esp_rom_crc32_le(0, jpeg((uint8_t) slot), s.up_len) != s.up_crc) err = "Couldn't save to the display's memory";
  if (err == nullptr) err = check_jpeg(jpeg((uint8_t) slot), s.up_len);
  if (err == nullptr) {
    const Header h{MAGIC, s.up_len, s.up_crc, s.next_id};
    if (esp_partition_write(s.part, slot * SLOT, &h, sizeof(h)) != ESP_OK || !used((uint8_t) slot))
      err = "Couldn't save to the display's memory";
  }
  if (err != nullptr) {
    erase_slot_((uint8_t) slot);
    return err;
  }
  id = s.next_id++;
  s.cfg.order[s.cfg.count++] = (uint8_t) slot;
  s.dirty = true;
  ESP_LOGI(TAG, "Added photo %u (%u bytes, %u of %u)", (unsigned) id, (unsigned) s.up_len, s.cfg.count, s.slots);
  return nullptr;
}
inline bool remove(uint32_t id) {
  auto &s = st();
  std::lock_guard<std::recursive_mutex> g(s.lock);
  const int slot = find(id);
  if (slot < 0) return false;
  uint8_t n = 0;
  for (uint8_t i = 0; i < s.cfg.count; i++)
    if (s.cfg.order[i] != slot) s.cfg.order[n++] = s.cfg.order[i];
  s.cfg.count = n;
  s.dirty = true;
  erase_slot_((uint8_t) slot);
  ESP_LOGI(TAG, "Removed photo %u (%u left)", (unsigned) id, n);
  return true;
}
// New order, as ids separated by commas. Photos left out keep their place at the end.
inline void reorder(const std::string &ids) {
  auto &s = st();
  std::lock_guard<std::recursive_mutex> g(s.lock);
  uint8_t order[MAX_SLOTS], n = 0;
  bool seen[MAX_SLOTS] = {};
  auto add = [&](int slot) {
    if (slot >= 0 && !seen[slot]) {
      seen[slot] = true;
      order[n++] = (uint8_t) slot;
    }
  };
  const char *p = ids.c_str();
  while (*p != '\0') {
    char *end = nullptr;
    const unsigned long id = strtoul(p, &end, 10);
    if (end == p) break;
    add(find(id));
    p = *end == ',' ? end + 1 : end;
  }
  for (uint8_t i = 0; i < s.cfg.count; i++) add(s.cfg.order[i]);
  memcpy(s.cfg.order, order, n);
  s.dirty = true;
}
inline void show(uint32_t id) {
  std::lock_guard<std::recursive_mutex> g(st().lock);
  st().show_id = id;
}
inline void set_options(uint32_t secs, bool shuffle, int bright) {
  auto &s = st();
  std::lock_guard<std::recursive_mutex> g(s.lock);
  if (secs >= MIN_SECS && secs <= MAX_SECS) s.cfg.secs = secs;
  s.cfg.shuffle = shuffle ? 1 : 0;
  if (bright >= 10 && bright <= 100 && bright != s.cfg.bright) {
    s.cfg.bright = (uint8_t) bright;
    s.changed = true;
  }
  s.dirty = true;
}
// Everything the page needs, as JSON fields
inline void json(std::string &out) {
  auto &s = st();
  std::lock_guard<std::recursive_mutex> g(s.lock);
  out += "\"max\":" + std::to_string(s.slots) + ",\"maxb\":" + std::to_string(MAX_JPEG);
  out += ",\"secs\":" + std::to_string(s.cfg.secs) + ",\"shuf\":" + std::to_string(s.cfg.shuffle);
  out += ",\"br\":" + std::to_string(s.cfg.bright) + ",\"cur\":" + std::to_string(s.current) + ",\"photos\":[";
  for (uint8_t i = 0; i < s.cfg.count; i++) {
    if (i) out += ',';
    out += std::to_string(header(s.cfg.order[i]).id);
  }
  out += "]";
}
// Main loop, before a factory reset: wipe every photo
inline void erase_all() {
  auto &s = st();
  std::lock_guard<std::recursive_mutex> g(s.lock);
  for (uint8_t i = 0; i < s.slots; i++) {
    if (used(i)) erase_slot_(i);
    esphome::App.feed_wdt();
  }
  s.cfg.count = 0;
}

}  // namespace photos
