// src/radio.cpp
#include "radio.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <BLEDevice.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>
#include <string.h>

static Device       s_dev[RADIO_MAX_DEVICES];
static bool         s_used[RADIO_MAX_DEVICES];
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint8_t s_channel = 1;

static constexpr uint32_t CHANNEL_DWELL_MS = 220;
static constexpr float    RSSI_ALPHA       = 0.3f;

// ---------------------------------------------------------------- tabela

static void upsert(const uint8_t mac[6], DevKind kind, Vendor vendor,
                   bool rotating, bool phoneLike, int8_t rssi) {
  uint32_t now = millis();
  portENTER_CRITICAL(&s_mux);
  int freeSlot = -1, oldest = -1;
  uint32_t oldestSeen = UINT32_MAX;
  for (int i = 0; i < RADIO_MAX_DEVICES; i++) {
    if (!s_used[i]) { if (freeSlot < 0) freeSlot = i; continue; }
    Device& d = s_dev[i];
    if (d.kind == kind && memcmp(d.mac, mac, 6) == 0) {
      d.rssi = d.rssi + RSSI_ALPHA * ((float)rssi - d.rssi);
      d.lastSeen = now;
      d.hits++;
      if (vendor != VENDOR_NONE) d.vendor = vendor;
      if (phoneLike) d.phoneLike = true;
      portEXIT_CRITICAL(&s_mux);
      return;
    }
    if (d.lastSeen < oldestSeen) { oldestSeen = d.lastSeen; oldest = i; }
  }
  int slot = freeSlot >= 0 ? freeSlot : oldest;
  if (slot >= 0) {
    Device& d = s_dev[slot];
    memcpy(d.mac, mac, 6);
    d.kind = kind;
    d.vendor = vendor;
    d.rotating = rotating;
    d.phoneLike = phoneLike;
    d.rssi = rssi;
    d.firstSeen = now;
    d.lastSeen = now;
    d.hits = 1;
    s_used[slot] = true;
  }
  portEXIT_CRITICAL(&s_mux);
}

int radioSnapshot(Device* out, int maxOut, uint32_t windowMs) {
  uint32_t now = millis();
  int n = 0;
  portENTER_CRITICAL(&s_mux);
  for (int i = 0; i < RADIO_MAX_DEVICES && n < maxOut; i++) {
    if (s_used[i] && now - s_dev[i].lastSeen <= windowMs) out[n++] = s_dev[i];
  }
  portEXIT_CRITICAL(&s_mux);
  return n;
}

void radioPrune(uint32_t olderThanMs) {
  uint32_t now = millis();
  portENTER_CRITICAL(&s_mux);
  for (int i = 0; i < RADIO_MAX_DEVICES; i++) {
    if (s_used[i] && now - s_dev[i].lastSeen > olderThanMs) s_used[i] = false;
  }
  portEXIT_CRITICAL(&s_mux);
}

uint8_t radioChannel() { return s_channel; }

const char* vendorName(Vendor v) {
  switch (v) {
    case VENDOR_APPLE:     return "Apple";
    case VENDOR_SAMSUNG:   return "Samsung";
    case VENDOR_GOOGLE:    return "Google/Android";
    case VENDOR_MICROSOFT: return "Microsoft";
    default:               return "";
  }
}

const char* kindName(DevKind k) {
  switch (k) {
    case KIND_WIFI_AP:     return "Wi-Fi AP";
    case KIND_WIFI_CLIENT: return "Wi-Fi";
    default:               return "BLE";
  }
}

// ---------------------------------------------------------------- Wi-Fi

static inline bool isGroupAddr(const uint8_t* a) { return a[0] & 0x01; }
// Bit „locally administered” — tak wyglądają losowe adresy prywatne telefonów.
static inline bool isLocalAddr(const uint8_t* a) { return a[0] & 0x02; }

static void wifiSniffer(void* buf, wifi_promiscuous_pkt_type_t type) {
  if (type != WIFI_PKT_MGMT && type != WIFI_PKT_DATA) return;
  const wifi_promiscuous_pkt_t* pkt = (const wifi_promiscuous_pkt_t*)buf;
  const uint8_t* f = pkt->payload;
  int len = pkt->rx_ctrl.sig_len;
  if (len < 24) return;
  int8_t rssi = pkt->rx_ctrl.rssi;
  uint8_t fc0 = f[0], fc1 = f[1];
  uint8_t ftype = (fc0 >> 2) & 0x3;
  uint8_t subtype = (fc0 >> 4) & 0xF;
  const uint8_t* addr2 = f + 10;   // nadawca
  if (isGroupAddr(addr2)) return;

  if (ftype == 0) {                       // zarządzanie
    if (subtype == 8) {                   // beacon — AP, BSSID jest stały
      upsert(addr2, KIND_WIFI_AP, VENDOR_NONE, false, false, rssi);
    } else if (subtype == 4) {            // probe request — szukający sieci telefon/laptop
      upsert(addr2, KIND_WIFI_CLIENT, VENDOR_NONE, isLocalAddr(addr2), true, rssi);
    }
  } else if (ftype == 2) {                // dane
    bool toDS = fc1 & 0x01, fromDS = fc1 & 0x02;
    if (toDS && !fromDS) {
      // Klient połączony z jakąś siecią. Adres prywatny jest tu stały dla
      // danej sieci, więc da się go nauczyć — dlatego rotating = false.
      upsert(addr2, KIND_WIFI_CLIENT, VENDOR_NONE, false, true, rssi);
    }
  }
}

static void channelHopTask(void*) {
  uint8_t ch = 1;
  for (;;) {
    esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
    s_channel = ch;
    ch = ch >= 13 ? 1 : ch + 1;
    vTaskDelay(pdMS_TO_TICKS(CHANNEL_DWELL_MS));
  }
}

static void wifiStart() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  wifi_promiscuous_filter_t filter = {};
  filter.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA;
  esp_wifi_set_promiscuous_filter(&filter);
  esp_wifi_set_promiscuous_rx_cb(&wifiSniffer);
  esp_wifi_set_promiscuous(true);
  xTaskCreatePinnedToCore(channelHopTask, "chhop", 3072, nullptr, 2, nullptr, 0);
}

// ---------------------------------------------------------------- BLE

static bool parseMac(const char* s, uint8_t out[6]) {
  unsigned v[6];
  if (sscanf(s, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) return false;
  for (int i = 0; i < 6; i++) out[i] = (uint8_t)v[i];
  return true;
}

static Vendor vendorFromCompany(uint16_t cid) {
  switch (cid) {
    case 0x004C: return VENDOR_APPLE;
    case 0x0075: return VENDOR_SAMSUNG;
    case 0x00E0: return VENDOR_GOOGLE;
    case 0x0006: return VENDOR_MICROSOFT;
    default:     return VENDOR_NONE;
  }
}

static Vendor vendorFromService(uint16_t uuid) {
  switch (uuid) {
    case 0xFE9F: case 0xFEF3: case 0xFCF1: case 0xFE2C: return VENDOR_GOOGLE;   // Google / Fast Pair
    case 0xFD5A: case 0xFD69:                           return VENDOR_SAMSUNG;
    case 0xFD6F:                                        return VENDOR_GOOGLE;   // powiadomienia o narażeniu
    default:                                            return VENDOR_NONE;
  }
}

class ScanCallbacks : public BLEAdvertisedDeviceCallbacks {
  void onResult(BLEAdvertisedDevice dev) override {
    uint8_t mac[6];
    if (!parseMac(dev.getAddress().toString().c_str(), mac)) return;

    Vendor vendor = VENDOR_NONE;
    if (dev.haveManufacturerData()) {
      String md = dev.getManufacturerData();
      if (md.length() >= 2) {
        uint16_t cid = (uint8_t)md[0] | ((uint16_t)(uint8_t)md[1] << 8);
        vendor = vendorFromCompany(cid);
      }
    }
    if (vendor == VENDOR_NONE && dev.haveServiceUUID()) {
      BLEUUID u = dev.getServiceUUID();
      if (u.bitSize() == 16) vendor = vendorFromService(u.getNative()->uuid.uuid16);
    }

    // Typ adresu 0 = publiczny (stały). Losowy statyczny (dwa najstarsze bity
    // = 11) też się nie zmienia. Resztę (adresy rozwiązywalne) telefony
    // zmieniają mniej więcej co 15 minut.
    bool publicAddr = (int)dev.getAddressType() == 0;
    bool staticRandom = !publicAddr && (mac[0] & 0xC0) == 0xC0;
    bool rotating = !publicAddr && !staticRandom;

    upsert(mac, KIND_BLE, vendor, rotating, vendor != VENDOR_NONE, (int8_t)dev.getRSSI());
  }
};

static void bleTask(void*) {
  BLEDevice::init("");
  BLEScan* scan = BLEDevice::getScan();
  scan->setAdvertisedDeviceCallbacks(new ScanCallbacks(), true /* duplikaty = świeże RSSI */);
  scan->setActiveScan(false);   // pasywnie: nie wysyłamy zapytań
  scan->setInterval(160);       // 100 ms
  scan->setWindow(80);          // 50% czasu radia, reszta dla Wi-Fi
  for (;;) {
    scan->start(4, false);
    scan->clearResults();
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

void radioStart() {
  wifiStart();
  xTaskCreatePinnedToCore(bleTask, "blescan", 6144, nullptr, 3, nullptr, 0);
}
