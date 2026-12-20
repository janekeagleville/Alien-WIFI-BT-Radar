// src/known_db.cpp
#include "known_db.h"

#include <Arduino.h>
#include <Preferences.h>
#include <unordered_set>

static constexpr int MAX_KNOWN = 1000;   // 1000 × 8 B = 8 kB w NVS (partycja ma 24 kB)
static const char* NS = "radar";

static std::unordered_set<uint64_t> s_known;
static uint8_t s_baseline[SENS_LEVELS] = {0, 0, 0};
static uint8_t s_sens = 1;
static bool    s_dirty = false;

static uint64_t key(DevKind kind, const uint8_t mac[6]) {
  uint64_t k = (uint64_t)kind << 48;
  for (int i = 0; i < 6; i++) k |= (uint64_t)mac[i] << (8 * (5 - i));
  return k;
}

void dbLoad() {
  Preferences p;
  p.begin(NS, true);
  size_t bytes = p.getBytesLength("known");
  if (bytes > 0 && bytes % sizeof(uint64_t) == 0) {
    size_t n = bytes / sizeof(uint64_t);
    uint64_t* buf = (uint64_t*)malloc(bytes);
    if (buf) {
      p.getBytes("known", buf, bytes);
      for (size_t i = 0; i < n; i++) s_known.insert(buf[i]);
      free(buf);
    }
  }
  p.getBytes("base", s_baseline, sizeof(s_baseline));
  s_sens = p.getUChar("sens", 1);
  if (s_sens >= SENS_LEVELS) s_sens = 1;
  p.end();
  Serial.printf("db: %d known, baseline %u/%u/%u\n", (int)s_known.size(),
                s_baseline[0], s_baseline[1], s_baseline[2]);
}

void dbSave() {
  if (!s_dirty) return;
  size_t n = s_known.size();
  uint64_t* buf = (uint64_t*)malloc(n * sizeof(uint64_t) + 1);
  if (!buf) return;
  size_t i = 0;
  for (uint64_t k : s_known) buf[i++] = k;
  Preferences p;
  p.begin(NS, false);
  p.putBytes("known", buf, n * sizeof(uint64_t));
  p.putBytes("base", s_baseline, sizeof(s_baseline));
  p.putUChar("sens", s_sens);
  p.end();
  free(buf);
  s_dirty = false;
  Serial.printf("db: saved %d known\n", (int)n);
}

void dbClear() {
  s_known.clear();
  memset(s_baseline, 0, sizeof(s_baseline));
  s_dirty = true;
  dbSave();
}

bool dbIsKnown(DevKind kind, const uint8_t mac[6]) {
  return s_known.count(key(kind, mac)) > 0;
}

bool dbAdd(DevKind kind, const uint8_t mac[6]) {
  if ((int)s_known.size() >= MAX_KNOWN) return false;
  bool added = s_known.insert(key(kind, mac)).second;
  if (added) s_dirty = true;
  return added;
}

int dbCount() { return (int)s_known.size(); }

uint8_t dbBaseline(int sens) { return s_baseline[sens]; }

void dbRaiseBaseline(int sens, uint8_t count) {
  if (count > s_baseline[sens]) { s_baseline[sens] = count; s_dirty = true; }
}

uint8_t dbSensitivity() { return s_sens; }

void dbSetSensitivity(uint8_t s) {
  if (s < SENS_LEVELS && s != s_sens) { s_sens = s; s_dirty = true; }
}
