// src/radio.h — pasywny nasłuch Wi-Fi (beacony, probe requesty, ramki danych)
// i BLE (reklamy). Nic nie jest wysyłane w eter.
#pragma once
#include <stdint.h>

enum DevKind : uint8_t {
  KIND_WIFI_AP     = 0,  // punkt dostępowy (beacon) — np. router albo hotspot w telefonie
  KIND_WIFI_CLIENT = 1,  // klient Wi-Fi (probe request albo ramka danych) — telefon, laptop
  KIND_BLE         = 2,  // urządzenie Bluetooth LE
};

enum Vendor : uint8_t {
  VENDOR_NONE = 0,
  VENDOR_APPLE,
  VENDOR_SAMSUNG,
  VENDOR_GOOGLE,
  VENDOR_MICROSOFT,
};

struct Device {
  uint8_t  mac[6];
  DevKind  kind;
  Vendor   vendor;
  bool     rotating;   // losowy, zmieniany co kilkanaście minut adres (iOS/Android)
  bool     phoneLike;  // wygląda na telefon / akcesorium telefonu
  float    rssi;       // wygładzone RSSI [dBm]
  uint32_t firstSeen;  // millis()
  uint32_t lastSeen;   // millis()
  uint32_t hits;
};

constexpr int RADIO_MAX_DEVICES = 256;

void radioStart();
// Kopia tabeli urządzeń widzianych w ostatnich `windowMs` (bezpieczna wątkowo).
int  radioSnapshot(Device* out, int maxOut, uint32_t windowMs);
// Usuwa wpisy niewidziane dłużej niż `olderThanMs`.
void radioPrune(uint32_t olderThanMs);
uint8_t radioChannel();

const char* vendorName(Vendor v);
const char* kindName(DevKind k);
