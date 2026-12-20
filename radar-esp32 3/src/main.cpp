// src/main.cpp — radar obcych telefonów
//
// Płytka nasłuchuje pasywnie Wi-Fi i BLE. W trybie nauki zapisuje wszystko,
// co jest w pobliżu (domownicy, sąsiedzi, sprzęt). Potem w trybie czuwania
// podnosi alarm, gdy pojawi się nowe urządzenie wyglądające na telefon.
// Im silniejszy sygnał, tym bliżej rysowana jest sylwetka i tym częściej
// piszczy alarm.
//
// Dotyk:
//   krótkie stuknięcie (dół ekranu)   — zmiana czułości (daleko/średnio/blisko)
//   krótkie stuknięcie (reszta)       — wyciszenie alarmu na 2 min
//   przytrzymanie 2 s                 — nauka 2 min (dopisz obecnych do znanych)
//   przytrzymanie 8 s                 — wyczyszczenie bazy i nauka od zera (5 min)
//   przytrzymanie 15 s                — wyłączenie (włącza się przyciskiem PWR)

#include <Arduino.h>
#include <math.h>
#include "hw/hw.h"
#include "radio.h"
#include "known_db.h"
#include "radar_ui.h"

// ------------------------------------------------------------ ustawienia

static const int8_t   SENS_RSSI[SENS_LEVELS]  = {-85, -75, -65};   // próg alarmu [dBm]
static const char*    SENS_NAME[SENS_LEVELS]  = {"FAR", "MEDIUM", "NEAR"};
static constexpr uint32_t LEARN_FIRST_MS      = 5 * 60 * 1000;    // pierwsze uruchomienie
static constexpr uint32_t LEARN_MORE_MS       = 2 * 60 * 1000;    // „dopisz obecnych”
static constexpr uint32_t MUTE_MS             = 2 * 60 * 1000;
static constexpr uint32_t HOLD_LEARN_MS       = 2000;
static constexpr uint32_t HOLD_RESET_MS       = 8000;
static constexpr uint32_t HOLD_OFF_MS         = 15000;
static constexpr uint32_t BLE_WINDOW_MS       = 20000;   // BLE reklamuje się co ~1 s
static constexpr uint32_t WIFI_WINDOW_MS      = 90000;   // telefon w spoczynku szuka sieci rzadko
static constexpr uint32_t CONFIRM_MS          = 4000;    // obcy musi być widoczny tyle czasu
static constexpr uint32_t ALARM_HOLD_MS       = 15000;   // alarm trwa jeszcze tyle po zniknięciu
static constexpr uint32_t SWEEP_PERIOD_MS     = 3000;
static constexpr float    RSSI_FAR            = -95.0f;
static constexpr float    RSSI_NEAR           = -40.0f;

enum Mode { MODE_LEARN, MODE_WATCH };

static Mode     s_mode = MODE_WATCH;
static uint32_t s_learnUntil = 0;
static uint32_t s_muteUntil = 0;
static uint32_t s_alarmSince = 0;      // 0 = brak alarmu
static uint32_t s_lastIntruderAt = 0;
static uint32_t s_nextBeepAt = 0;
static uint32_t s_flashUntil = 0;
static uint32_t s_touchDownAt = 0;
static int16_t  s_touchX = 0, s_touchY = 0;
static uint32_t s_lastSave = 0;
static uint32_t s_excessSince = 0;
static uint32_t s_lastBeepAt = 0;

static Device   s_snap[RADIO_MAX_DEVICES];
static RadarView s_view;

// ------------------------------------------------------------ pomocnicze

static float closeness(float rssi) {
  float c = (rssi - RSSI_FAR) / (RSSI_NEAR - RSSI_FAR);
  return c < 0 ? 0 : (c > 1 ? 1 : c);
}

// Bardzo zgrubna odległość z modelu tłumienia (ściany potrafią ją zawyżyć 2-3×).
static float estimateMeters(const Device& d) {
  float ref = d.kind == KIND_BLE ? -59.0f : -42.0f;   // RSSI w odległości 1 m
  return powf(10.0f, (ref - d.rssi) / (10.0f * 2.7f));
}

// Stały, pseudolosowy kąt dla urządzenia. Radio nie zna kierunku — kąt służy
// tylko temu, żeby kropki się nie nakładały.
static float angleFor(const Device& d) {
  uint32_t h = 2166136261u;
  for (int i = 0; i < 6; i++) { h ^= d.mac[i]; h *= 16777619u; }
  h ^= d.kind; h *= 16777619u;
  return (float)(h % 3600) / 10.0f;
}

static uint32_t windowFor(const Device& d) {
  return d.kind == KIND_BLE ? BLE_WINDOW_MS : WIFI_WINDOW_MS;
}

static void startLearning(uint32_t durationMs) {
  s_mode = MODE_LEARN;
  s_learnUntil = millis() + durationMs;
  s_alarmSince = 0;
  Serial.printf("learning for %lu s\n", (unsigned long)(durationMs / 1000));
}

static void triple(uint16_t f) {
  hwBeep(f, 60); hwBeep(0, 40); hwBeep(f, 60); hwBeep(0, 40); hwBeep(f, 60);
}

// ------------------------------------------------------------ wyłączanie

// AXP2101 odcina wszystkie napięcia. Ponowne włączenie robi sam układ zasilania
// po krótkim naciśnięciu przycisku PWR — nie zależy to od firmware'u.
static void powerOff() {
  Serial.println("power off");
  dbSave();
  hwBeep(1200, 90); hwBeep(800, 90); hwBeep(500, 160);
  uiMessage("POWER OFF", "press PWR button to start");
  delay(1800);
  hwDisplaySleep(true);
  delay(100);
  hwPowerOff();
  for (;;) delay(1000);   // gdy zasilanie z USB podtrzyma układ, po prostu stój
}

// ------------------------------------------------------------ dotyk

static void handleTouch() {
  const HwTouch& t = hwTouch();
  uint32_t now = millis();
  if (t.justPressed) { s_touchDownAt = now; s_touchX = t.x; s_touchY = t.y; }

  s_view.holdProgress = 0;
  s_view.holdLabel = nullptr;
  uint32_t held = (t.down && s_touchDownAt) ? now - s_touchDownAt : 0;
  if (t.down && held > 600) {
    if (held < HOLD_LEARN_MS) {
      s_view.holdProgress = (float)held / HOLD_LEARN_MS;
      s_view.holdLabel = "hold: learn";
    } else if (held < HOLD_RESET_MS) {
      s_view.holdProgress = (float)(held - HOLD_LEARN_MS) / (HOLD_RESET_MS - HOLD_LEARN_MS);
      s_view.holdLabel = "release: learn / hold: RESET";
    } else if (held < HOLD_OFF_MS) {
      s_view.holdProgress = (float)(held - HOLD_RESET_MS) / (HOLD_OFF_MS - HOLD_RESET_MS);
      s_view.holdLabel = "release: RESET / hold: OFF";
    } else {
      s_view.holdProgress = 1;
      s_view.holdLabel = "release: POWER OFF";
    }
  }

  if (!t.justReleased || !s_touchDownAt) return;
  held = now - s_touchDownAt;
  s_touchDownAt = 0;

  if (held >= HOLD_OFF_MS) {
    powerOff();
  } else if (held >= HOLD_RESET_MS) {
    dbClear();
    startLearning(LEARN_FIRST_MS);
    triple(600);
  } else if (held >= HOLD_LEARN_MS) {
    startLearning(LEARN_MORE_MS);
    hwBeep(900, 120);
  } else if (held < 600) {
    if (s_touchY > 340) {
      uint8_t s = (dbSensitivity() + 1) % SENS_LEVELS;
      dbSetSensitivity(s);
      hwBeep(1000 + 300 * s, 50);
    } else if (s_alarmSince) {
      s_muteUntil = now + MUTE_MS;
      hwBeep(500, 80);
    }
  }
}

// ------------------------------------------------------------ logika

struct Candidate { const Device* d; };

void setup() {
  hwInit();
  hwDisplayBrightness(3);
  uiInit();
  dbLoad();
  radioStart();
  if (dbCount() == 0) startLearning(LEARN_FIRST_MS);
  hwBeep(1200, 60);
}

void loop() {
  uint32_t now = millis();
  hwInputUpdate();
  handleTouch();

  if (s_mode == MODE_LEARN && (int32_t)(now - s_learnUntil) >= 0) {
    s_mode = MODE_WATCH;
    dbSave();
    hwBeep(1500, 80);
    Serial.printf("learning done: %d known\n", dbCount());
  }

  int n = radioSnapshot(s_snap, RADIO_MAX_DEVICES, WIFI_WINDOW_MS);
  int sens = dbSensitivity();
  float thr = SENS_RSSI[sens];

  // --- klasyfikacja
  int known = 0, rotatingStrong[SENS_LEVELS] = {0, 0, 0};
  const Device* intruders[RADIO_MAX_DEVICES];
  int nIntr = 0;
  const Device* rotating[RADIO_MAX_DEVICES];
  int nRot = 0;
  s_view.nBlips = 0;

  for (int i = 0; i < n; i++) {
    const Device& d = s_snap[i];
    if (now - d.lastSeen > windowFor(d)) continue;

    if (s_mode == MODE_LEARN && !d.rotating) dbAdd(d.kind, d.mac);
    bool isKnown = !d.rotating && dbIsKnown(d.kind, d.mac);
    if (isKnown) known++;

    if (d.rotating && d.phoneLike) {
      for (int s = 0; s < SENS_LEVELS; s++) if (d.rssi >= SENS_RSSI[s]) rotatingStrong[s]++;
      if (d.rssi >= thr) rotating[nRot++] = &d;
    }

    // Obcy o stałym adresie: nowe urządzenie powyżej progu, widoczne od kilku sekund.
    bool confirmed = now - d.firstSeen >= CONFIRM_MS && d.hits >= 2;
    bool strangeStable = s_mode == MODE_WATCH && !d.rotating && !isKnown && confirmed && d.rssi >= thr &&
                         (d.phoneLike || d.kind == KIND_WIFI_AP);
    if (strangeStable) intruders[nIntr++] = &d;

    if (s_view.nBlips < UI_MAX_BLIPS) {
      Blip& b = s_view.blips[s_view.nBlips++];
      b.angleDeg = angleFor(d);
      b.closeness = closeness(d.rssi);
      b.cls = strangeStable ? BLIP_INTRUDER : (isKnown || d.rssi < thr ? BLIP_KNOWN : BLIP_OTHER);
    }
  }

  if (s_mode == MODE_LEARN) {
    for (int s = 0; s < SENS_LEVELS; s++) dbRaiseBaseline(s, (uint8_t)rotatingStrong[s]);
  }

  // Telefony z losowym adresem: alarm, gdy jest ich więcej niż zwykle.
  int excess = rotatingStrong[sens] - (int)dbBaseline(sens);
  if (s_mode == MODE_WATCH && excess > 0) {
    if (!s_excessSince) s_excessSince = now;
    if (now - s_excessSince >= CONFIRM_MS) {
      // Za obcych uznaj `excess` najświeżej zauważonych.
      for (int k = 0; k < excess && nRot > 0; k++) {
        int best = 0;
        for (int j = 1; j < nRot; j++) if (rotating[j]->firstSeen > rotating[best]->firstSeen) best = j;
        intruders[nIntr++] = rotating[best];
        rotating[best] = rotating[--nRot];
      }
    }
  } else {
    s_excessSince = 0;
  }

  const Device* primary = nullptr;
  for (int i = 0; i < nIntr; i++) if (!primary || intruders[i]->rssi > primary->rssi) primary = intruders[i];
  // Oznacz na radarze także obcych z losowym adresem.
  for (int i = 0; i < nIntr; i++) {
    float a = angleFor(*intruders[i]);
    for (int b = 0; b < s_view.nBlips; b++) if (s_view.blips[b].angleDeg == a) s_view.blips[b].cls = BLIP_INTRUDER;
  }

  // --- stan alarmu
  static Device s_lastPrimary;
  if (primary) {
    s_lastPrimary = *primary;
    s_lastIntruderAt = now;
    if (!s_alarmSince) {
      s_alarmSince = now;
      s_nextBeepAt = now;
      Serial.printf("ALIEN: %s %s %02X:%02X:%02X:%02X:%02X:%02X %.0f dBm\n", kindName(primary->kind),
                    vendorName(primary->vendor), primary->mac[0], primary->mac[1], primary->mac[2],
                    primary->mac[3], primary->mac[4], primary->mac[5], primary->rssi);
      if ((int32_t)(now - s_muteUntil) >= 0) triple(2200);
    }
  } else if (s_alarmSince && now - s_lastIntruderAt > ALARM_HOLD_MS) {
    s_alarmSince = 0;
    Serial.println("alarm cleared");
  }

  bool alarm = s_alarmSince != 0;
  bool muted = (int32_t)(now - s_muteUntil) < 0;
  float c = alarm ? closeness(s_lastPrimary.rssi) : 0;

  // Sygnał: im bliżej, tym wyżej i częściej (od ~1,4 s do ~0,15 s).
  if (alarm && !muted && (int32_t)(now - s_nextBeepAt) >= 0) {
    uint16_t freq = (uint16_t)(700 + 1300 * c);
    hwBeep(freq, 70);
    s_flashUntil = now + 120;
    s_lastBeepAt = now;
    s_nextBeepAt = now + (uint32_t)(1400 - 1250 * c);
  }

  // --- widok
  s_view.sweepDeg = fmodf((float)(now % SWEEP_PERIOD_MS) * 360.0f / SWEEP_PERIOD_MS, 360.0f);
  s_view.alarm = alarm;
  s_view.flash = (int32_t)(now - s_flashUntil) < 0;
  s_view.showPerson = alarm;
  {
    // Rozbłysk zsynchronizowany z piskiem (im bliżej, tym częściej) i spokojne
    // oddychanie między piskami — także gdy alarm jest wyciszony.
    float breath = 0.30f + 0.25f * sinf((float)now * 2.0f * (float)M_PI / 1300.0f);
    float flash = muted ? 0.0f : expf(-(float)(now - s_lastBeepAt) / 220.0f);
    s_view.pulse = flash > breath ? flash : breath;
  }
  if (alarm) {
    s_view.personAngleDeg = angleFor(s_lastPrimary);
    s_view.personCloseness = c;
  }

  if (s_mode == MODE_LEARN) {
    uint32_t left = (s_learnUntil - now) / 1000;
    static char title[32];
    snprintf(title, sizeof(title), "LEARNING %lu:%02lu", (unsigned long)(left / 60), (unsigned long)(left % 60));
    s_view.title = title;
    s_view.titleColor = rgb(255, 210, 0);
    snprintf(s_view.info, sizeof(s_view.info), "memorising surroundings");
  } else if (alarm) {
    s_view.title = muted ? "ALIEN (muted)" : "ALIEN";
    s_view.titleColor = ((now / 300) % 2 && !muted) ? rgb(255, 40, 30) : rgb(255, 140, 120);
    float m = estimateMeters(s_lastPrimary);
    const char* v = vendorName(s_lastPrimary.vendor);
    if (m < 1.0f) snprintf(s_view.info, sizeof(s_view.info), "<1 m | %s %s", kindName(s_lastPrimary.kind), v);
    else snprintf(s_view.info, sizeof(s_view.info), "~%.0f m | %s %s", m, kindName(s_lastPrimary.kind), v);
  } else {
    s_view.title = "SCANNING";
    s_view.titleColor = rgb(80, 255, 120);
    snprintf(s_view.info, sizeof(s_view.info), "channel %u | database %d", radioChannel(), dbCount());
  }
  snprintf(s_view.bottom1, sizeof(s_view.bottom1), "known %d | alien %d | on air %d", known, nIntr, s_view.nBlips);
  snprintf(s_view.bottom2, sizeof(s_view.bottom2), "sensitivity: %s", SENS_NAME[sens]);

  uiRender(s_view);

  // --- porządki
  static uint32_t lastPrune = 0;
  if (now - lastPrune > 30000) { radioPrune(5 * 60 * 1000); lastPrune = now; }
  if (now - s_lastSave > 60000) { dbSave(); s_lastSave = now; }
}
