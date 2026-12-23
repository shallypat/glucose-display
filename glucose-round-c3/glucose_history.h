#pragma once
// Glucose history for the Freenove display: every reading the display has seen
// (LibreLinkUp's history backfill, each live reading, or Nightscout entries),
// sorted oldest first, kept for 24 hours. Used by the graph, the change (delta)
// and the stats page. Also holds the list of people the LibreLinkUp account follows.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace ghist {

struct Pt {
  uint32_t t;   // Unix time (UTC)
  uint16_t mg;  // mg/dL
};

static constexpr uint32_t KEEP_S = 24 * 3600 + 900;  // 24 h plus a little slack
static constexpr uint32_t SAME_S = 30;               // readings closer than this are the same reading

inline std::vector<Pt> &pts() {
  static std::vector<Pt> v = [] {
    std::vector<Pt> x;
    x.reserve(1600);  // 24 h of one-minute readings, allocated once
    return x;
  }();
  return v;
}

inline size_t size() { return pts().size(); }
inline void clear() { pts().clear(); }

// Add one reading; a reading within 30 s of an existing one replaces it
inline void add(int64_t t, int mg) {
  if (t <= 0 || mg <= 0 || mg > 1000)
    return;
  auto &v = pts();
  const uint32_t ut = (uint32_t) t;
  auto it = std::lower_bound(v.begin(), v.end(), ut > SAME_S ? ut - SAME_S : 0,
                             [](const Pt &p, uint32_t x) { return p.t < x; });
  if (it != v.end() && it->t <= ut + SAME_S) {
    it->mg = (uint16_t) mg;
    return;
  }
  v.insert(it, Pt{ut, (uint16_t) mg});
}

// Drop readings older than 24 h
inline void prune(int64_t now) {
  if (now <= (int64_t) KEEP_S)
    return;
  const uint32_t cut = (uint32_t) (now - KEEP_S);
  auto &v = pts();
  auto it = std::lower_bound(v.begin(), v.end(), cut, [](const Pt &p, uint32_t x) { return p.t < x; });
  v.erase(v.begin(), it);
}

struct Stats {
  float hours{0};    // how much time the readings cover
  float mean{0};     // mg/dL, time-weighted
  float below{0};      // % of time below 4.0 mmol/L (< 72 mg/dL)
  float in{0};         // % of time 4.0-10.0 mmol/L (72-180 mg/dL)
  float above{0};      // % of time 10.0-14.0 mmol/L (181-252 mg/dL)
  float very_high{0};  // % of time above 14.0 mmol/L (> 252 mg/dL)
  int lowest{0};
  int highest{0};
  int count{0};
};

// Stats over the last `window` seconds. Each reading counts for the time until the
// next one (capped at 15 min, so gaps in the data don't count), which keeps one-minute
// live readings and 15-minute history readings fairly weighted against each other.
inline Stats stats(int64_t now, int64_t window) {
  Stats s;
  const auto &v = pts();
  const int64_t from = now - window;
  double wsum = 0, msum = 0, wb = 0, wi = 0, wa = 0, wv = 0;
  for (size_t i = 0; i < v.size(); i++) {
    const int64_t t = v[i].t;
    if (t < from || t > now + 60)
      continue;
    const int64_t next = (i + 1 < v.size()) ? (int64_t) v[i + 1].t : now;
    double w = (double) std::min<int64_t>(std::max<int64_t>(next - t, 60), 900);
    const int mg = v[i].mg;
    wsum += w;
    msum += w * mg;
    if (mg < 72)
      wb += w;
    else if (mg > 252)
      wv += w;
    else if (mg > 180)
      wa += w;
    else
      wi += w;
    if (s.count == 0 || mg < s.lowest)
      s.lowest = mg;
    if (s.count == 0 || mg > s.highest)
      s.highest = mg;
    s.count++;
  }
  if (wsum <= 0)
    return s;
  s.hours = (float) (wsum / 3600.0);
  s.mean = (float) (msum / wsum);
  s.below = (float) (wb * 100.0 / wsum);
  s.in = (float) (wi * 100.0 / wsum);
  s.above = (float) (wa * 100.0 / wsum);
  s.very_high = (float) (wv * 100.0 / wsum);
  return s;
}

// Change over the last 5 minutes (mg/dL), like Nightscout's delta. The value 5 min
// before the current reading is read off the history, interpolating between the two
// readings either side if they are no more than 20 min apart. False if there is no
// history around then (e.g. just after start-up with no backfill yet).
inline bool delta5(int64_t t_cur, int mg_cur, float &out) {
  const auto &v = pts();
  if (t_cur <= 0 || mg_cur <= 0 || v.empty())
    return false;
  const uint32_t target = (uint32_t) (t_cur - 300);
  auto b = std::lower_bound(v.begin(), v.end(), target, [](const Pt &p, uint32_t x) { return p.t < x; });
  if (b == v.end())
    return false;
  if (b->t <= target + 60 && b->t + 60 >= target && b->t < (uint32_t) t_cur) {
    out = (float) (mg_cur - b->mg);  // a reading right at 5 min ago
    return true;
  }
  if (b == v.begin())
    return false;
  auto a = b - 1;
  if (b->t - a->t > 1200)
    return false;
  const float f = (float) (target - a->t) / (float) (b->t - a->t);
  out = (float) mg_cur - (a->mg + f * (b->mg - a->mg));
  return true;
}

}  // namespace ghist

// People this LibreLinkUp account follows (from /llu/connections), for the picker
namespace gconn {
struct Conn {
  std::string id;    // patientId
  std::string name;  // first name + last initial
};
inline std::vector<Conn> &list() {
  static std::vector<Conn> v;
  return v;
}
}  // namespace gconn
