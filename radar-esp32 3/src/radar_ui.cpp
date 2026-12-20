// src/radar_ui.cpp
#include "radar_ui.h"

#include <Arduino.h>
#include <math.h>
#include "hw/hw.h"

static constexpr int   W = HW_W;            // 466
static constexpr int   H = HW_H;            // 466
static constexpr int   CX = W / 2;
static constexpr int   CY = H / 2;
static constexpr int   R = 220;             // promień tarczy radaru
static constexpr float TRAIL_DEG = 70.0f;   // długość „ogona” wiązki
static constexpr int   TRAIL_SLICES = 35;

static uint16_t* s_bg = nullptr;             // wstępnie narysowane tło (PSRAM)

uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

// alpha: 0 → a, 255 → b. Zielony trafia do górnej połowy słowa, więc trzy
// kanały mnożą się naraz i nie nachodzą na siebie.
static inline uint16_t blend(uint16_t a, uint16_t b, uint8_t alpha) {
  uint32_t al = alpha >> 3;                                   // 0..31
  uint32_t x = ((uint32_t)a | ((uint32_t)a << 16)) & 0x07E0F81Fu;
  uint32_t y = ((uint32_t)b | ((uint32_t)b << 16)) & 0x07E0F81Fu;
  uint32_t r = ((x * (32 - al) + y * al) >> 5) & 0x07E0F81Fu;
  return (uint16_t)(r | (r >> 16));
}

static inline float rad(float deg) { return deg * (float)M_PI / 180.0f; }

// Kąt 0° = góra, rośnie zgodnie z ruchem wskazówek zegara.
static inline void polar(float deg, float r, int16_t& x, int16_t& y) {
  x = (int16_t)lroundf(CX + r * sinf(rad(deg)));
  y = (int16_t)lroundf(CY - r * cosf(rad(deg)));
}

// ------------------------------------------------------------ tło

static void buildBackground() {
  size_t bytes = (size_t)W * H * sizeof(uint16_t);
  s_bg = (uint16_t*)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!s_bg) { Serial.println("ui: no PSRAM for background"); return; }
  for (int y = 0; y < H; y++) {
    for (int x = 0; x < W; x++) {
      float dx = x - CX + 0.5f, dy = y - CY + 0.5f;
      float d = sqrtf(dx * dx + dy * dy);
      uint16_t c;
      if (d <= R) {
        float t = 1.0f - d / R;                            // jaśniej w środku
        c = rgb(0, (uint8_t)(14 + 34 * t), (uint8_t)(4 + 10 * t));
        bool grid = ((x - CX + 1000) % 37 == 0) || ((y - CY + 1000) % 37 == 0);
        if (grid) c = blend(c, rgb(0, 90, 30), 70);
      } else if (d <= R + 4) {
        c = rgb(0, 150, 55);                               // jasna obręcz
      } else if (d <= R + 9) {
        c = rgb(20, 28, 22);                               // ramka
      } else {
        c = 0;
      }
      s_bg[y * W + x] = c;
    }
  }
}

void uiInit() {
  buildBackground();
  Arduino_Canvas* cv = hwCanvas();
  cv->setFont(u8g2_font_unifont_t_polish);
  cv->setUTF8Print(true);
}

// ------------------------------------------------------------ tarcza

static void drawScale(Arduino_Canvas* cv, bool alarm) {
  uint16_t ring = alarm ? rgb(150, 40, 20) : rgb(0, 120, 45);
  uint16_t cross = alarm ? rgb(110, 30, 15) : rgb(0, 95, 35);
  for (int r = R / 4; r < R; r += R / 4) cv->drawCircle(CX, CY, r, ring);
  cv->drawFastHLine(CX - R, CY, 2 * R, cross);
  cv->drawFastVLine(CX, CY - R, 2 * R, cross);
  for (int a = 0; a < 360; a += 10) {
    int16_t x0, y0, x1, y1;
    polar((float)a, R - (a % 30 == 0 ? 12 : 6), x0, y0);
    polar((float)a, R, x1, y1);
    cv->drawLine(x0, y0, x1, y1, ring);
  }
}

static void drawSweep(Arduino_Canvas* cv, float sweep, bool alarm) {
  const float step = TRAIL_DEG / TRAIL_SLICES;
  for (int i = TRAIL_SLICES - 1; i >= 0; i--) {   // od najstarszego do najnowszego
    float t = 1.0f - (float)i / TRAIL_SLICES;
    float a0 = sweep - (i + 1) * step, a1 = sweep - i * step + 0.4f;
    int16_t x0, y0, x1, y1;
    polar(a0, R, x0, y0);
    polar(a1, R, x1, y1);
    uint8_t g = (uint8_t)(28 + 150 * t * t);
    uint16_t c = alarm ? rgb((uint8_t)(20 + 130 * t * t), (uint8_t)(10 + 40 * t * t), 0)
                       : rgb(0, g, (uint8_t)(10 + 50 * t * t));
    cv->fillTriangle(CX, CY, x0, y0, x1, y1, c);
  }
  int16_t x, y;
  polar(sweep, R, x, y);
  uint16_t line = alarm ? rgb(255, 120, 60) : rgb(120, 255, 150);
  cv->drawLine(CX, CY, x, y, line);
  cv->drawLine(CX + 1, CY, x + 1, y, line);
  cv->drawLine(CX, CY + 1, x, y + 1, line);
}

static void drawBlips(Arduino_Canvas* cv, const RadarView& v, uint32_t now) {
  for (int i = 0; i < v.nBlips; i++) {
    const Blip& b = v.blips[i];
    float r = (1.0f - b.closeness) * (R - 14) + 6;
    int16_t x, y;
    polar(b.angleDeg, r, x, y);
    // Poświata luminoforu: najjaśniej tuż po przejściu wiązki.
    float delta = fmodf(v.sweepDeg - b.angleDeg + 720.0f, 360.0f);
    float glow = 1.0f - 0.75f * (delta / 360.0f);
    switch (b.cls) {
      case BLIP_KNOWN:
        cv->fillCircle(x, y, 2, rgb(0, (uint8_t)(90 * glow + 40), (uint8_t)(30 * glow)));
        break;
      case BLIP_OTHER:
        cv->fillCircle(x, y, 3, rgb((uint8_t)(190 * glow), (uint8_t)(190 * glow), 0));
        break;
      default: {
        uint8_t red = (uint8_t)(120 + 135 * glow);
        cv->fillCircle(x, y, 5, rgb(red, 30, 20));
        int pulse = 8 + (int)((now / 60) % 10);
        cv->drawCircle(x, y, pulse, rgb(red, 40, 30));
        break;
      }
    }
  }
}

// ------------------------------------------------------------ sylwetka

// Sylwetka człowieka jako pole odległości (SDF) z gładkich brył: elips i
// „stożków zaokrąglonych” (kapsuł o różnym promieniu na końcach), tak jak
// rysuje się anatomię — szyja, barki, klatka, talia, biodra, zwężające się
// kończyny, dłonie i stopy. Współrzędne są w jednostkach wysokości postaci
// (y w dół, 0 = czubek głowy, 1 = stopy), oś x w środku ciała.
struct Cone    { float ax, ay, ar, bx, by, br; };  // odcinek A→B, promień ar→br
struct Ellipse { float cx, cy, rx, ry; };

static const Ellipse kEllipses[] = {
  { 0.000f, 0.066f, 0.050f, 0.064f},   // głowa
  { 0.000f, 0.258f, 0.118f, 0.088f},   // klatka piersiowa
  { 0.000f, 0.468f, 0.100f, 0.062f},   // miednica
  {-0.068f, 0.785f, 0.036f, 0.070f},   // łydka L (mięsień)
  { 0.068f, 0.785f, 0.036f, 0.070f},   // łydka P
  {-0.226f, 0.548f, 0.020f, 0.042f},   // dłoń L
  { 0.226f, 0.548f, 0.020f, 0.042f},   // dłoń P
};

static const Cone kCones[] = {
  { 0.000f, 0.118f, 0.024f,   0.000f, 0.168f, 0.030f},   // szyja
  {-0.030f, 0.172f, 0.030f,  -0.122f, 0.198f, 0.038f},   // bark L (mięsień czworoboczny)
  { 0.030f, 0.172f, 0.030f,   0.122f, 0.198f, 0.038f},   // bark P
  { 0.000f, 0.300f, 0.098f,   0.000f, 0.405f, 0.082f},   // brzuch i talia
  { 0.000f, 0.405f, 0.082f,   0.000f, 0.445f, 0.092f},   // przejście w biodra
  {-0.128f, 0.205f, 0.040f,  -0.172f, 0.355f, 0.029f},   // ramię L
  {-0.172f, 0.355f, 0.029f,  -0.218f, 0.505f, 0.020f},   // przedramię L
  { 0.128f, 0.205f, 0.040f,   0.172f, 0.355f, 0.029f},   // ramię P
  { 0.172f, 0.355f, 0.029f,   0.218f, 0.505f, 0.020f},   // przedramię P
  {-0.052f, 0.480f, 0.060f,  -0.064f, 0.715f, 0.036f},   // udo L
  {-0.064f, 0.715f, 0.036f,  -0.070f, 0.925f, 0.022f},   // goleń L
  {-0.070f, 0.930f, 0.022f,  -0.090f, 0.975f, 0.017f},   // stopa L
  { 0.052f, 0.480f, 0.060f,   0.064f, 0.715f, 0.036f},   // udo P
  { 0.064f, 0.715f, 0.036f,   0.070f, 0.925f, 0.022f},   // goleń P
  { 0.070f, 0.930f, 0.022f,   0.090f, 0.975f, 0.017f},   // stopa P
};

// Głębokość punktu w bryle: > 0 w środku, < 0 na zewnątrz (w jednostkach wysokości).
static float coneDepth(float px, float py, const Cone& c) {
  float vx = c.bx - c.ax, vy = c.by - c.ay;
  float t = ((px - c.ax) * vx + (py - c.ay) * vy) / (vx * vx + vy * vy);
  if (t < 0) t = 0; else if (t > 1) t = 1;
  float dx = px - (c.ax + t * vx), dy = py - (c.ay + t * vy);
  return (c.ar + t * (c.br - c.ar)) - sqrtf(dx * dx + dy * dy);
}

static float ellipseDepth(float px, float py, const Ellipse& e) {
  float nx = (px - e.cx) / e.rx, ny = (py - e.cy) / e.ry;
  return (1.0f - sqrtf(nx * nx + ny * ny)) * (e.rx < e.ry ? e.rx : e.ry);
}

static float bodyDepth(float px, float py) {
  float d = -1.0f;
  for (const Ellipse& e : kEllipses) { float v = ellipseDepth(px, py, e); if (v > d) d = v; }
  for (const Cone& c : kCones)       { float v = coneDepth(px, py, c);    if (v > d) d = v; }
  return d;
}

// Maska: głębokość w pikselach (−GLOW..127). Margines GLOW na poświatę dookoła.
static constexpr int GLOW = 10;
static int8_t* s_mask = nullptr;
static int s_maskH = 0, s_maskW = 0, s_maskRows = 0;

static void buildMask(int h) {
  if (h == s_maskH && s_mask) return;
  int w = (int)(h * 0.50f) + 2 * GLOW;
  int rows = h + 2 * GLOW;
  free(s_mask);
  s_mask = (int8_t*)heap_caps_malloc((size_t)w * rows, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!s_mask) { s_maskH = 0; return; }
  for (int y = 0; y < rows; y++) {
    for (int x = 0; x < w; x++) {
      float px = (x - w / 2 + 0.5f) / h, py = (y - GLOW + 0.5f) / h;
      float d = bodyDepth(px, py) * h;
      if (d < -GLOW) d = -GLOW; else if (d > 127) d = 127;
      s_mask[y * w + x] = (int8_t)lroundf(d);
    }
  }
  s_maskW = w;
  s_maskH = h;
  s_maskRows = rows;
}

static void drawPerson(Arduino_Canvas* cv, const RadarView& v, uint32_t now) {
  int h = 110 + (int)(180 * v.personCloseness);    // bliżej = większy
  h &= ~15;                                         // rzadziej przeliczana maska
  buildMask(h);
  if (!s_mask) return;
  int w = s_maskW, rows = s_maskRows;

  // Pozycja: im bliżej, tym bliżej środka; cała postać mieści się w tarczy.
  float r = (1.0f - v.personCloseness) * (R - 14);
  float maxR = R - 0.55f * h;
  if (maxR < 0) maxR = 0;
  if (r > maxR) r = maxR;
  int16_t cx, cy;
  polar(v.personAngleDeg, r, cx, cy);
  int x0 = cx - w / 2, y0 = cy - h / 2 - GLOW + 16;   // nieco niżej: nad głową jest tytuł

  // Pulsowanie: jasność całej postaci idzie za `pulse` (rozbłysk przy każdym
  // sygnale dźwiękowym, a między nimi powolne „oddychanie”).
  float pl = v.pulse < 0 ? 0 : (v.pulse > 1 ? 1 : v.pulse);
  uint8_t k = (uint8_t)(255 * pl);
  bool red = v.alarm;
  uint16_t rim  = blend(red ? rgb(150, 50, 40) : rgb(70, 150, 90),  red ? rgb(255, 190, 170) : rgb(220, 255, 230), k);
  uint16_t glow = blend(red ? rgb(140, 20, 10) : rgb(10, 120, 50),  red ? rgb(255, 60, 30)   : rgb(80, 255, 140), k);
  uint16_t body = blend(red ? rgb(70, 8, 4)    : rgb(0, 60, 30),    red ? rgb(200, 35, 20)   : rgb(20, 190, 90), k);
  uint16_t core = blend(red ? rgb(150, 40, 25) : rgb(40, 150, 80),  red ? rgb(255, 150, 110) : rgb(160, 255, 190), k);
  int glowMax = 70 + (int)(185 * pl);               // zasięg i siła poświaty
  int contour = h / 26 < 4 ? 4 : h / 26;            // odstęp linii konturowych
  int scan = (int)((now / 12) % rows);              // przesuwająca się linia skanu

  uint16_t* fb = cv->getFramebuffer();
  for (int y = 0; y < rows; y++) {
    int sy = y0 + y;
    if (sy < 0 || sy >= H) continue;
    const int8_t* row = s_mask + y * w;
    bool scanRow = abs(y - scan) < 2;
    for (int x = 0; x < w; x++) {
      int d = row[x];
      if (d <= -GLOW) continue;
      int sx = x0 + x;
      if (sx < 0 || sx >= W) continue;
      uint16_t& px = fb[sy * W + sx];
      if (d < 0) {                                   // poświata na zewnątrz
        int a = (GLOW + d) * (GLOW + d) * glowMax / (GLOW * GLOW);
        px = blend(px, glow, (uint8_t)a);
      } else if (d <= 1) {                           // ostry, jasny kontur
        px = rim;
      } else {
        // Wnętrze: jaśniej przy krawędzi i w osi ciała (efekt holograficzny),
        // a cienkie linie stałej głębokości rysują kształt mięśni.
        int a = 175 - d * 5;
        if (a < 95) a = 95;
        uint16_t c = blend(px, body, (uint8_t)a);
        // Miękkie światło wzdłuż osi ciała, słabnące ku bokom.
        int ax = abs(x - w / 2);
        int coreA = (40 + (int)(80 * pl)) - ax * 80 * 12 / (h + 1);
        if (coreA > 0) c = blend(c, core, (uint8_t)coreA);
        if (d % contour == 0) c = blend(c, glow, 110);
        if (scanRow) c = blend(c, rim, 170);
        px = c;
      }
    }
  }
}

// ------------------------------------------------------------ tekst

static void centerText(Arduino_Canvas* cv, const char* s, int baselineY, uint8_t size, uint16_t color) {
  if (!s || !*s) return;
  cv->setTextSize(size);
  int16_t bx, by;
  uint16_t bw, bh;
  cv->getTextBounds(s, 0, 0, &bx, &by, &bw, &bh);
  cv->setTextColor(color);
  cv->setCursor(CX - (int)bw / 2 - bx, baselineY);
  cv->print(s);
}

static void drawHold(Arduino_Canvas* cv, const RadarView& v) {
  if (v.holdProgress <= 0) return;
  int steps = (int)(v.holdProgress * 120);
  for (int i = 0; i < steps; i++) {
    int16_t x, y;
    polar(i * 3.0f, R - 4, x, y);
    cv->fillCircle(x, y, 3, rgb(255, 210, 0));
  }
  centerText(cv, v.holdLabel, CY + 6, 2, rgb(255, 210, 0));
}

// ------------------------------------------------------------ ramka

void uiRender(const RadarView& v) {
  Arduino_Canvas* cv = hwCanvas();
  uint16_t* fb = cv->getFramebuffer();
  uint32_t now = millis();
  if (s_bg) memcpy(fb, s_bg, (size_t)W * H * sizeof(uint16_t));
  else cv->fillScreen(0);

  drawSweep(cv, v.sweepDeg, v.alarm);
  drawScale(cv, v.alarm);
  drawBlips(cv, v, now);
  if (v.showPerson) drawPerson(cv, v, now);

  if (v.flash) {
    for (int i = 0; i < 6; i++) cv->drawCircle(CX, CY, R - i, rgb(255, 40, 30));
  }

  centerText(cv, v.title, 78, 2, v.titleColor);
  centerText(cv, v.info, 104, 1, v.alarm ? rgb(255, 160, 140) : rgb(150, 230, 170));
  centerText(cv, v.bottom1, 382, 1, rgb(150, 230, 170));
  centerText(cv, v.bottom2, 404, 1, rgb(90, 170, 110));
  drawHold(cv, v);

  hwDisplayPush();
}

void uiMessage(const char* title, const char* sub) {
  Arduino_Canvas* cv = hwCanvas();
  cv->fillScreen(0);
  cv->drawCircle(CX, CY, R, rgb(0, 120, 45));
  centerText(cv, title, CY - 4, 2, rgb(80, 255, 120));
  centerText(cv, sub, CY + 30, 1, rgb(150, 230, 170));
  hwDisplayPush();
}
