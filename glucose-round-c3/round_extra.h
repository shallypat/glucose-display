#pragma once
// Extras for the ESP32-C3 round touch display:
//  - curve::  the graph as one smooth line (same method as the 4" display), worked out once
//             and kept, because the screen is drawn in four passes and this chip has no
//             floating-point unit.
//  - nsfill:: "Zukka + Nightscout" source: which readings are missing, what to ask
//             Nightscout for, and reading its reply.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "glucose_history.h"

namespace rx {
// Sources that use Bluetooth: "ble" (Zukka only) and "auto" (Zukka, with Nightscout behind it)
inline bool is_bt(const std::string &s) { return s == "ble" || s == "auto"; }
// Your own readings either way, so the graph carries over between these when switching
inline bool is_own(const std::string &s) { return s == "ns" || is_bt(s); }
}  // namespace rx

namespace curve {

static constexpr int COLS = 129;         // graph width in pixels
static constexpr float JOIN_S = 1860.0f;  // readings further apart than 31 min aren't joined

struct Curve {
  float v[COLS];            // mg/dL at the middle of each pixel column; < 0 = no line there
  std::vector<int> alone;   // readings (index into ghist::pts()) with no neighbour to join
};

// The curve for the window starting at win_start, `win` seconds long. Passes through the
// readings without overshooting them (monotone cubic, Fritsch-Butland), after averaging
// readings less than 4 min apart to even out minute-to-minute wobble. The newest reading is
// left exactly as read. Only worked out again when the readings, the length or the time
// (30 s steps) change.
inline const Curve &get(int64_t win_start, int64_t win) {
  static Curve c;
  static int64_t k_start = -1, k_win = -1;
  static size_t k_n = 0;
  static uint32_t k_t0 = 0, k_t1 = 0, k_sum = 0;
  const auto &h = ghist::pts();
  uint32_t sum = 0;
  for (const auto &p : h)
    sum = sum * 31 + p.mg;
  const uint32_t t0 = h.empty() ? 0 : h.front().t, t1 = h.empty() ? 0 : h.back().t;
  if (win_start / 30 == k_start && win == k_win && h.size() == k_n && t0 == k_t0 && t1 == k_t1 && sum == k_sum)
    return c;
  k_start = win_start / 30;
  k_win = win;
  k_n = h.size();
  k_t0 = t0;
  k_t1 = t1;
  k_sum = sum;

  for (float &x : c.v)
    x = -1.0f;
  c.alone.clear();
  // Readings in the window, plus up to 31 min before it so the line runs in from the edge
  int a = 0, b = (int) h.size();
  while (a < b && (int64_t) h[a].t < win_start - (int64_t) JOIN_S)
    a++;
  while (b > a && (int64_t) h[b - 1].t > win_start + win + 60)
    b--;
  const int n = b - a;
  if (n <= 0)
    return c;
  auto T = [&](int i) { return (float) ((int64_t) h[a + i].t - win_start); };
  std::vector<float> S(n);
  for (int i = 0; i < n; i++) {
    float ws = 1.0f, vs = h[a + i].mg;
    if (i < n - 1) {
      for (int j = i - 1; j >= 0 && h[a + i].t - h[a + j].t <= 240; j--) {
        const float w = 1.0f - (h[a + i].t - h[a + j].t) / 300.0f;
        ws += w;
        vs += w * h[a + j].mg;
      }
      for (int j = i + 1; j < n && h[a + j].t - h[a + i].t <= 240; j++) {
        const float w = 1.0f - (h[a + j].t - h[a + i].t) / 300.0f;
        ws += w;
        vs += w * h[a + j].mg;
      }
    }
    S[i] = vs / ws;
  }
  auto joined = [&](int i) { return i >= 0 && i + 1 < n && T(i + 1) - T(i) <= JOIN_S; };
  auto slope = [&](int i) -> float {
    const bool hl = joined(i - 1), hr = joined(i);
    const float dl = hl ? (S[i] - S[i - 1]) / (T(i) - T(i - 1)) : 0.0f;
    const float dr = hr ? (S[i + 1] - S[i]) / (T(i + 1) - T(i)) : 0.0f;
    if (hl && hr) {
      if (dl * dr <= 0.0f)
        return 0.0f;
      const float h0 = T(i) - T(i - 1), h1 = T(i + 1) - T(i);
      return 3.0f * (h0 + h1) / ((2.0f * h1 + h0) / dl + (h1 + 2.0f * h0) / dr);
    }
    return hl ? dl : dr;
  };
  const float spx = (float) win / (float) (COLS - 1);
  int j = 0, mj = -1;
  float m0 = 0, m1 = 0;
  for (int x = 0; x < COLS && n >= 2; x++) {
    const float tc = (x + 0.5f) * spx;
    if (tc < T(0) || tc > T(n - 1))
      continue;
    while (j < n - 2 && T(j + 1) < tc)
      j++;
    if (!joined(j))
      continue;
    if (j != mj) {
      m0 = slope(j);
      m1 = slope(j + 1);
      mj = j;
    }
    const float hh = T(j + 1) - T(j), u = (tc - T(j)) / hh, u2 = u * u, u3 = u2 * u;
    c.v[x] = std::max(1.0f, (2 * u3 - 3 * u2 + 1) * S[j] + (u3 - 2 * u2 + u) * hh * m0 +
                                (-2 * u3 + 3 * u2) * S[j + 1] + (u3 - u2) * hh * m1);
  }
  for (int i = 0; i < n; i++)
    if (!joined(i - 1) && !joined(i) && T(i) >= 0.0f)
      c.alone.push_back(a + i);
  return c;
}

}  // namespace curve

namespace nsfill {

static constexpr int GAP_S = 660;       // more than 11 min without a reading = readings missing
static constexpr int MAX_COUNT = 180;   // readings per request, to keep replies small (memory)
static constexpr size_t MAX_BODY = 20000;

struct Plan {
  bool go{false};
  int count{0};
  int64_t before{0};  // 0 = the newest readings; otherwise only those before this time
};

// Gaps Nightscout had nothing for: when to ask again (30 min, then 2 h, then 4.5 h...)
struct Dead {
  int64_t before;
  uint32_t since_ms, wait_ms;
  int tries;
};
inline std::vector<Dead> &dead() {
  static std::vector<Dead> d;
  return d;
}

// What to ask Nightscout for next, looking back `win` seconds. `lost` = no readings are coming
// over Bluetooth, so keep asking for the newest one (newest_done: already asked this time).
inline Plan plan(int64_t now, int64_t win, bool lost, bool newest_done, uint32_t ms) {
  Plan p;
  const auto &h = ghist::pts();
  const int64_t from = now - win;
  auto count_for = [](int64_t s) { return (int) std::min<int64_t>(MAX_COUNT, s / 60 + 5); };
  // The newest readings first
  const int64_t last = h.empty() ? from : std::max<int64_t>(from, h.back().t);
  if (!newest_done && (now - last > GAP_S || (lost && now - last > 45))) {
    p.go = true;
    p.count = count_for(now - last);
    return p;
  }
  // Then gaps further back, newest gap first
  for (int i = (int) h.size() - 1; i >= 0; i--) {
    const int64_t end = h[i].t;
    if (end <= from)
      break;
    const int64_t start = i > 0 ? std::max<int64_t>(from, h[i - 1].t) : from;
    if (end - start <= GAP_S)
      continue;
    bool skip = false;
    for (const auto &d : dead())
      if (d.before == end && ms - d.since_ms < d.wait_ms)
        skip = true;
    if (skip)
      continue;
    p.go = true;
    p.count = count_for(end - start);
    p.before = end;
    return p;
  }
  return p;
}

// Nightscout had nothing new for this gap: leave it a while
inline void nothing_for(int64_t before, uint32_t ms) {
  if (before == 0)
    return;
  for (auto &d : dead()) {
    if (d.before == before) {
      d.tries = std::min(d.tries + 1, 6);
      d.since_ms = ms;
      d.wait_ms = 1800000UL * d.tries * d.tries;
      return;
    }
  }
  if (dead().size() >= 24)
    dead().erase(dead().begin());
  dead().push_back({before, ms, 1800000UL, 1});
}

inline std::string url(const std::string &base, const std::string &token, const Plan &p) {
  std::string u = base + "/api/v1/entries/sgv.txt?count=" + std::to_string(p.count);
  if (p.before != 0) {
    char b[64];
    // find[date][$lt]=<milliseconds>
    snprintf(b, sizeof(b), "&find%%5Bdate%%5D%%5B%%24lt%%5D=%lld000", (long long) p.before);
    u += b;
  }
  if (!token.empty())
    u += "&token=" + token;
  return u;
}

struct Reply {
  int lines{0};      // readings in the reply
  int added{0};      // of those, new to the display
  int64_t t{0};      // newest reading
  int mg{0};
  std::string dir;
};

// Plain-text reply, one reading a line: "dateString" <tab> date(ms) <tab> sgv <tab> "direction" ...
// Read a line at a time, straight into the stored readings
inline Reply read(const std::string &body) {
  Reply r;
  const bool cut = body.size() >= MAX_BODY;  // cut short: the last line may be partial
  size_t pos = 0;
  while (pos < body.size()) {
    size_t eol = body.find('\n', pos);
    if (eol == std::string::npos) {
      if (cut)
        break;
      eol = body.size();
    }
    std::string f[4];
    size_t s = pos;
    int k = 0;
    for (size_t i = pos; i <= eol && k < 4; i++) {
      if (i != eol && body[i] != '\t' && body[i] != ',')
        continue;
      size_t a = s, b = i;
      while (a < b && (body[a] == '"' || body[a] == ' '))
        a++;
      while (b > a && (body[b - 1] == '"' || body[b - 1] == ' ' || body[b - 1] == '\r'))
        b--;
      f[k++] = body.substr(a, b - a);
      s = i + 1;
    }
    pos = eol + 1;
    if (k < 3)
      continue;
    const int64_t t = strtoll(f[1].c_str(), nullptr, 10) / 1000LL;
    const int mg = atoi(f[2].c_str());
    if (t < 1600000000LL || mg <= 0 || mg > 1000)
      continue;
    r.lines++;
    const size_t before = ghist::size();
    ghist::add(t, mg);
    if (ghist::size() > before)
      r.added++;
    if (t > r.t) {
      r.t = t;
      r.mg = mg;
      r.dir = f[3];
    }
  }
  return r;
}

}  // namespace nsfill
