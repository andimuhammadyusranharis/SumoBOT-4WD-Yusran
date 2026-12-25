/*
  SumoBot 4WD, kendali stik PS3 (DualShock 3) lewat Bluetooth
  Board  : ESP32 DevKit 38-pin ("ESP32 Dev Module"), core esp32 4.0.0
  Driver : 2x BTS7960 (IBT-2), dua motor per sisi diparalel
  Serial : 115200 baud (hanya untuk memantau)

  Pin sama dengan sketch Uji_Motor_Serial dan layout PCB:
             RPWM   LPWM   R_EN+L_EN (dijembatani)
  J1 KIRI    IO26   IO27   IO25
  J2 KANAN   IO12   IO13   IO14

  KENDALI
    START              : aktifkan motor (kedua analog harus di tengah)
    Analog kiri  Y     : maju / mundur
    Analog kanan X     : belok / putar di tempat
    R1 ditahan         : tenaga penuh
    L1 ditahan         : pelan, untuk mengatur posisi
    X (silang)/SELECT  : BERHENTI seketika, motor nonaktif sampai START ditekan lagi

  LED stik: 1 = tersambung, motor nonaktif.  2 = motor aktif.

  LED biru ESP32 (IO2): menyala = stik tersambung dan datanya masuk.

  PENGAMAN
    - Data stik hilang lebih dari 300 ms : motor berhenti.
    - Koneksi putus                      : motor nonaktif, perlu START lagi.
*/

#include <Arduino.h>
#include <esp_system.h>
#include <esp_gap_bt_api.h>
#include "src/ps3host/Ps3Controller.h"

// ================== SETELAN ==================
// Kosong  = pakai alamat asli ESP32 (ditampilkan di Serial Monitor), lalu tulis alamat itu ke stik.
// Diisi   = ESP32 memakai alamat yang sudah tersimpan di stik, contoh "a1:b2:c3:d4:e5:f6".
const char *MAC_BT = "";

// Ubah ke true bila sisi itu berputar mundur saat diperintah maju.
bool BALIK_KIRI  = false;
bool BALIK_KANAN = false;

const int PERSEN_NORMAL = 60;    // tanpa tombol
const int PERSEN_PENUH  = 100;   // R1 ditahan
const int PERSEN_PELAN  = 30;    // L1 ditahan
const int PERSEN_BELOK  = 70;    // kepekaan belok terhadap maju/mundur

const int      ZONA_MATI      = 15;   // analog -128..127, di bawah ini dianggap tengah
const uint32_t BATAS_DATA_MS  = 300;  // batas tanpa data dari stik
const uint32_t JEDA_RAMP      = 5;    // ms per langkah
const int      NAIK_RAMP      = 5;    // menambah tenaga: 0 ke penuh sekitar 0,26 detik
const int      TURUN_RAMP     = 15;   // mengurangi tenaga: penuh ke 0 sekitar 0,09 detik

const uint8_t  PIN_LED  = 2;          // LED bawaan papan ESP32, menyala saat HIGH

const uint32_t PWM_FREQ = 10000;      // Hz
const uint8_t  PWM_BIT  = 8;          // duty 0..255
// =============================================

struct Sisi {
  uint8_t pinR, pinL, pinEN;
  uint8_t chR, chL;     // kanal LEDC, hanya dipakai core ESP32 2.x
  bool *balik;
  int duty;             // duty sekarang, -255..255 (+ = maju)
  int target;
};

Sisi kiri  = {26, 27, 25, 0, 1, &BALIK_KIRI,  0, 0};
Sisi kanan = {12, 13, 14, 2, 3, &BALIK_KANAN, 0, 0};

// Data stik ditulis oleh task Bluetooth dan dibaca loop(), jadi dilindungi mux.
struct Stik {
  int8_t ly, rx;
  bool l1, r1;
  bool start, stop;     // ditahan sampai dibaca loop(), supaya tekanan singkat tidak hilang
  bool putus;
  uint8_t baterai;
  uint32_t waktu;
  bool adaData;
};
Stik bersama = {};
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

bool     aktif = false;
bool     tersambung = false;
bool     dataHilang = false;
uint32_t rampMs = 0;

// Catatan tahap koneksi: diisi task Bluetooth, dicetak loop().
struct Catatan { uint8_t jenis; int a, b; uint8_t alamat[6]; };
QueueHandle_t antrean = nullptr;

// ---------- keluaran ke driver ----------
void siapkanPwm(uint8_t pin, uint8_t ch) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  (void)ch;
  if (!ledcAttach(pin, PWM_FREQ, PWM_BIT)) Serial.printf("GAGAL menyiapkan PWM di IO%u\n", pin);
  ledcWrite(pin, 0);
#else
  ledcSetup(ch, PWM_FREQ, PWM_BIT);
  ledcAttachPin(pin, ch);
  ledcWrite(ch, 0);
#endif
}

void tulisPwm(uint8_t pin, uint8_t ch, int duty) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  (void)ch;
  ledcWrite(pin, duty);
#else
  (void)pin;
  ledcWrite(ch, duty);
#endif
}

void terapkan(Sisi &s) {
  int d = *s.balik ? -s.duty : s.duty;
  // Matikan sisi lawan lebih dulu supaya RPWM dan LPWM tidak pernah aktif bersamaan.
  if (d >= 0) { tulisPwm(s.pinL, s.chL, 0); tulisPwm(s.pinR, s.chR, d); }
  else        { tulisPwm(s.pinR, s.chR, 0); tulisPwm(s.pinL, s.chL, -d); }
}

void enable(bool on) {
  digitalWrite(kiri.pinEN, on ? HIGH : LOW);
  digitalWrite(kanan.pinEN, on ? HIGH : LOW);
}

void berhentiSeketika() {
  kiri.duty = kiri.target = 0;
  kanan.duty = kanan.target = 0;
  terapkan(kiri);
  terapkan(kanan);
  enable(false);
}

void rampSisi(Sisi &s) {
  // Berbalik arah selalu lewat nol: turunkan dulu, baru naik ke arah baru.
  int tujuan = ((long)s.duty * s.target < 0) ? 0 : s.target;
  int langkah = (abs(tujuan) < abs(s.duty)) ? TURUN_RAMP : NAIK_RAMP;
  if (s.duty < tujuan)      s.duty = min(s.duty + langkah, tujuan);
  else if (s.duty > tujuan) s.duty = max(s.duty - langkah, tujuan);
  terapkan(s);
}

// ---------- callback stik (berjalan di task Bluetooth, jangan sentuh motor di sini) ----------
void saatData() {
  const ps3_t &d = Ps3.data;
  const ps3_button_t &t = Ps3.event.button_down;
  portENTER_CRITICAL(&mux);
  bersama.ly = d.analog.stick.ly;
  bersama.rx = d.analog.stick.rx;
  bersama.l1 = d.button.l1;
  bersama.r1 = d.button.r1;
  if (t.start) bersama.start = true;
  if (t.cross || t.select || d.button.cross || d.button.select) bersama.stop = true;
  bersama.baterai = (uint8_t)d.status.battery;
  bersama.waktu = millis();
  bersama.adaData = true;
  portEXIT_CRITICAL(&mux);
}

void saatPutus() {
  portENTER_CRITICAL(&mux);
  bersama.putus = true;
  bersama.adaData = false;
  portEXIT_CRITICAL(&mux);
}

Stik ambilStik() {
  portENTER_CRITICAL(&mux);
  Stik s = bersama;
  bersama.start = bersama.stop = bersama.putus = false;
  portEXIT_CRITICAL(&mux);
  return s;
}

// ---------- diagnosa koneksi ----------
enum { D_SIAP = 1, D_KANAL, D_KONFIG, D_TUTUP, D_DITOLAK, D_MASUK, D_KELUAR, D_LAIN };  // 1-5 sama dengan ps3_int.h

extern "C" void ps3_diag(int tahap, int a, int b) {
  Catatan c = {(uint8_t)tahap, a, b, {0}};
  if (antrean) xQueueSend(antrean, &c, 0);
}

void saatGap(esp_bt_gap_cb_event_t ev, esp_bt_gap_cb_param_t *p) {
  Catatan c = {D_LAIN, (int)ev, 0, {0}};
  if (ev == ESP_BT_GAP_ACL_CONN_CMPL_STAT_EVT) {
    c.jenis = D_MASUK;
    c.a = p->acl_conn_cmpl_stat.stat;
    memcpy(c.alamat, p->acl_conn_cmpl_stat.bda, 6);
  } else if (ev == ESP_BT_GAP_ACL_DISCONN_CMPL_STAT_EVT) {
    c.jenis = D_KELUAR;
    c.a = p->acl_disconn_cmpl_stat.reason;
    memcpy(c.alamat, p->acl_disconn_cmpl_stat.bda, 6);
  }
  if (antrean) xQueueSend(antrean, &c, 0);
}

void cetakDiagnosa() {
  static uint32_t terakhir = 0;
  static int ditolak = 0;
  Catatan c;
  while (antrean && xQueueReceive(antrean, &c, 0) == pdTRUE) {
    const uint8_t *m = c.alamat;
    switch (c.jenis) {
      case D_SIAP:
        Serial.printf("[BT] ESP32 siap menerima stik (status %d, scan %d)\n", c.a, c.b);
        break;
      case D_MASUK:
        ditolak = 0;
        Serial.printf("[BT] 1/4 Perangkat %02x:%02x:%02x:%02x:%02x:%02x menghubungi ESP32 (status 0x%x)\n",
                      m[0], m[1], m[2], m[3], m[4], m[5], c.a);
        break;
      case D_KANAL:   Serial.printf("[BT] 2/4 Kanal %s dibuka (cid 0x%x)\n", c.a == 0x11 ? "kontrol" : "data", c.b); break;
      case D_KONFIG:  Serial.printf("[BT] 3/4 Kanal 0x%x disepakati (hasil %d)\n", c.a, c.b); break;
      case D_DITOLAK:
        if (++ditolak <= 5) Serial.printf("[BT] Paket tidak dikenal: panjang %d, awal 0x%04x\n", c.a, c.b);
        break;
      case D_TUTUP:   Serial.printf("[BT] Kanal 0x%x ditutup\n", c.a); break;
      case D_KELUAR:  Serial.printf("[BT] Perangkat terputus (sebab 0x%x)\n", c.a); break;
      default:        Serial.printf("[BT] Kejadian lain %d\n", c.a); break;
    }
  }
  if (!tersambung && antrean && millis() - terakhir >= 5000) {
    terakhir = millis();
    Serial.printf("Menunggu stik. Alamat ESP32: %s\n", Ps3.getAddress().c_str());
  }
}

// ---------- logika kendali ----------
int bersihkan(int v) {       // -128..127 menjadi -255..255 dengan zona mati, mulus dari nol
  int a = min(abs(v), 127);
  if (a <= ZONA_MATI) return 0;
  int k = (a - ZONA_MATI) * 255 / (127 - ZONA_MATI);
  return v < 0 ? -k : k;
}

void hitungTarget(const Stik &s) {
  int maju  = -bersihkan(s.ly);                          // analog didorong ke depan = nilai negatif
  int belok = bersihkan(s.rx) * PERSEN_BELOK / 100;      // + = ke kanan
  int ki = maju + belok;
  int ka = maju - belok;
  int terbesar = max(abs(ki), abs(ka));
  if (terbesar > 255) {                                  // jaga perbandingan kiri:kanan
    ki = ki * 255 / terbesar;
    ka = ka * 255 / terbesar;
  }
  int persen = s.l1 ? PERSEN_PELAN : (s.r1 ? PERSEN_PENUH : PERSEN_NORMAL);
  kiri.target  = ki * persen / 100;
  kanan.target = ka * persen / 100;
}

void nonaktifkan(const char *sebab) {
  berhentiSeketika();
  if (aktif) Serial.printf("Motor NONAKTIF: %s\n", sebab);
  if (aktif && tersambung) Ps3.setPlayer(1);
  aktif = false;
}

void perbaruiKendali() {
  Stik s = ambilStik();
  uint32_t now = millis();

  if (s.putus || (tersambung && !s.adaData)) {
    tersambung = false;
    dataHilang = false;
    nonaktifkan("koneksi stik putus");
    Serial.println("Stik terputus. Tekan tombol PS untuk menyambung lagi.");
  }
  if (!s.adaData) return;

  if (!tersambung) {
    tersambung = true;
    Serial.printf("[BT] 4/4 Stik TERSAMBUNG (baterai stik %s). Tekan START untuk mengaktifkan motor.\n",
                  s.baterai == 0xEE ? "sedang diisi" : s.baterai >= 4 ? "baik" : s.baterai == 3 ? "rendah" : "hampir habis");
  }

  // Waktu data bisa sedikit lebih baru dari now karena ditulis task lain.
  bool hilang = (int32_t)(now - s.waktu) > (int32_t)BATAS_DATA_MS;
  if (hilang) {
    if (!dataHilang) {
      berhentiSeketika();
      Serial.println("PERINGATAN: data stik hilang, motor dihentikan.");
    }
    dataHilang = true;
    return;
  }
  if (dataHilang) {
    dataHilang = false;
    Serial.println("Data stik kembali.");
    if (aktif) enable(true);
  }

  if (s.stop) {              // STOP selalu menang atas START
    nonaktifkan("tombol STOP");
    return;
  }
  if (s.start && !aktif) {
    if (bersihkan(s.ly) == 0 && bersihkan(s.rx) == 0) {
      aktif = true;
      enable(true);
      Ps3.setPlayer(2);
      Serial.println("Motor AKTIF");
    } else {
      Serial.println("Lepaskan kedua analog dulu, lalu tekan START lagi.");
    }
  }
  if (aktif) hitungTarget(s);
}

void perbaruiMotor() {
  if (!aktif || dataHilang) return;
  uint32_t now = millis();
  if (now - rampMs < JEDA_RAMP) return;
  rampMs = now;
  rampSisi(kiri);
  rampSisi(kanan);
}

void perbaruiLed() {
  digitalWrite(PIN_LED, (tersambung && !dataHilang) ? HIGH : LOW);
}

// Tampilkan nilai stik dan motor saat berubah, paling sering 5x per detik.
void tampilkan() {
  static uint32_t terakhir = 0;
  static int pLy = 0, pRx = 0, pKi = 0, pKa = 0;
  if (!tersambung || millis() - terakhir < 200) return;
  portENTER_CRITICAL(&mux);
  int ly = bersama.ly, rx = bersama.rx;
  portEXIT_CRITICAL(&mux);
  if (abs(ly - pLy) < 4 && abs(rx - pRx) < 4 && kiri.duty == pKi && kanan.duty == pKa) return;
  terakhir = millis();
  pLy = ly; pRx = rx; pKi = kiri.duty; pKa = kanan.duty;
  Serial.printf("analog Y %4d  X %4d | kiri %4d  kanan %4d | %s\n",
                ly, rx, kiri.duty, kanan.duty, aktif ? "aktif" : "nonaktif");
}

void setup() {
  // Driver dimatikan sebelum hal lain.
  pinMode(kiri.pinEN, OUTPUT);
  pinMode(kanan.pinEN, OUTPUT);
  enable(false);
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, LOW);

  Serial.begin(115200);
  delay(300);

  siapkanPwm(kiri.pinR, kiri.chR);
  siapkanPwm(kiri.pinL, kiri.chL);
  siapkanPwm(kanan.pinR, kanan.chR);
  siapkanPwm(kanan.pinL, kanan.chL);
  berhentiSeketika();

  Serial.println("\n=== SUMOBOT 4WD, KENDALI STIK PS3 ===");
  if (esp_reset_reason() == ESP_RST_BROWNOUT)
    Serial.println("PERINGATAN: ESP32 baru saja reset karena tegangan 5V turun (brownout).");

  antrean = xQueueCreate(24, sizeof(Catatan));
  Ps3.attach(saatData);
  Ps3.attachOnDisconnect(saatPutus);
  bool ok = (MAC_BT[0] != '\0') ? Ps3.begin(MAC_BT) : Ps3.begin();
  if (!ok) {
    Serial.println("GAGAL menyalakan Bluetooth. Periksa isi MAC_BT, lalu tekan tombol EN.");
    return;
  }
  esp_bt_gap_register_callback(saatGap);
  Serial.printf("Alamat Bluetooth ESP32: %s\n", Ps3.getAddress().c_str());
  Serial.println("Alamat ini harus tersimpan di stik. Tekan tombol PS untuk menyambung.");
}

void loop() {
  perbaruiKendali();
  perbaruiMotor();
  perbaruiLed();
  tampilkan();
  cetakDiagnosa();
  delay(1);
}
