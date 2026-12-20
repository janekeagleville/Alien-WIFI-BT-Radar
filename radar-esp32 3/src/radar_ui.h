// src/radar_ui.h — rysowanie radaru na okrągłym ekranie 466×466.
#pragma once
#include <stdint.h>

enum BlipClass : uint8_t {
  BLIP_KNOWN = 0,     // znane urządzenie — przyciemniona zielona kropka
  BLIP_OTHER = 1,     // nieznane, ale poniżej progu alarmu — żółtawa kropka
  BLIP_INTRUDER = 2,  // obcy powyżej progu — czerwony punkt
};

struct Blip {
  float   angleDeg;   // kąt na radarze (stały dla urządzenia; NIE jest to kierunek!)
  float   closeness;  // 0 = daleko (krawędź), 1 = tuż obok (środek)
  uint8_t cls;
};

constexpr int UI_MAX_BLIPS = 160;

struct RadarView {
  float sweepDeg = 0;
  Blip  blips[UI_MAX_BLIPS];
  int   nBlips = 0;

  bool  showPerson = false;      // pokaż sylwetkę obcego
  float personAngleDeg = 0;
  float personCloseness = 0;
  bool  alarm = false;           // tryb alarmu (czerwone akcenty)
  bool  flash = false;           // błysk w chwili sygnału dźwiękowego
  float pulse = 0;               // 0..1 — jasność pulsującej sylwetki

  const char* title = "";
  uint16_t    titleColor = 0x07E0;
  char  info[64] = "";           // linia pod tytułem (np. „~3 m · BLE Apple”)
  char  bottom1[64] = "";
  char  bottom2[64] = "";

  float holdProgress = 0;        // 0..1 — pasek przytrzymania palca
  const char* holdLabel = nullptr;
};

void uiInit();
void uiRender(const RadarView& v);
// Pełnoekranowy komunikat (np. przed wyłączeniem).
void uiMessage(const char* title, const char* sub);

uint16_t rgb(uint8_t r, uint8_t g, uint8_t b);
