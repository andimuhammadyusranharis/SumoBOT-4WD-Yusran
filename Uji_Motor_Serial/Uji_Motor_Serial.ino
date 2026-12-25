/*
  Uji motor SumoBot 4WD lewat Serial Monitor (tanpa stik PS)
  Board  : ESP32 DevKit 38-pin ("ESP32 Dev Module")
  Driver : 2x BTS7960 (IBT-2), dua motor per sisi diparalel
  Serial : 115200 baud, line ending "Newline"

  Pin sesuai Layout_PCB_Lubang_SumoBot_4WD.svg:
             RPWM   LPWM   R_EN+L_EN (dijembatani)
  J1 KIRI    IO26   IO27   IO25
  J2 KANAN   IO12   IO13   IO14

  Setiap gerakan berhenti sendiri setelah durasinya habis.
  Kirim x kapan saja untuk berhenti seketika.
*/

#include <Arduino.h>
#include <esp_system.h>

// Ubah ke true bila sisi itu berputar mundur saat diberi perintah maju.
bool BALIK_KIRI  = false;
bool BALIK_KANAN = false;

const uint32_t PWM_FREQ = 10000;  // Hz
const uint8_t  PWM_BIT  = 8;      // duty 0..255

const int      MAKS_PERSEN   = 100;
const uint32_t MAKS_DURASI   = 10000;  // ms
const uint32_t JEDA_RAMP     = 5;      // ms per langkah
const int      LANGKAH_RAMP  = 5;      // duty per langkah: 0 ke 255 sekitar 0,26 detik

struct Sisi {
  const char *nama;
  uint8_t pinR, pinL, pinEN;
  uint8_t chR, chL;     // kanal LEDC, hanya dipakai core ESP32 2.x
  bool *balik;
  int duty;             // duty sekarang, -255..255 (+ = maju)
  int target;
};

Sisi kiri  = {"KIRI",  26, 27, 25, 0, 1, &BALIK_KIRI,  0, 0};
Sisi kanan = {"KANAN", 12, 13, 14, 2, 3, &BALIK_KANAN, 0, 0};

int      persen = 30;      // kecepatan uji
uint32_t durasi = 1000;    // ms per gerakan
bool     bergerak = false;
uint32_t mulaiMs = 0, rampMs = 0;

// Urutan uji otomatis
struct Langkah { const char *nama; int8_t ki, ka; };
const Langkah URUTAN[] = {
  {"sisi KIRI maju",     1,  0}, {"sisi KIRI mundur",   -1,  0},
  {"sisi KANAN maju",    0,  1}, {"sisi KANAN mundur",   0, -1},
  {"MAJU",               1,  1}, {"MUNDUR",             -1, -1},
  {"PUTAR KIRI",        -1,  1}, {"PUTAR KANAN",         1, -1},
};
const int JML_LANGKAH = sizeof(URUTAN) / sizeof(URUTAN[0]);
int      langkah = -1;     // -1 = uji otomatis tidak berjalan
uint32_t jedaMs = 0;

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
  bergerak = false;
}

void gerak(const char *nama, int ki, int ka) {
  int d = persen * 255 / 100;
  kiri.target  = ki * d;
  kanan.target = ka * d;
  enable(true);
  bergerak = true;
  mulaiMs = millis();
  Serial.printf("> %s | %d%% | %lu ms\n", nama, persen, (unsigned long)durasi);
}

// ---------- pembaruan berkala ----------
void rampSisi(Sisi &s) {
  if (s.duty < s.target)      s.duty = min(s.duty + LANGKAH_RAMP, s.target);
  else if (s.duty > s.target) s.duty = max(s.duty - LANGKAH_RAMP, s.target);
  terapkan(s);
}

void perbaruiMotor() {
  if (!bergerak) return;
  uint32_t now = millis();
  if (now - mulaiMs >= durasi) kiri.target = kanan.target = 0;
  if (now - rampMs < JEDA_RAMP) return;
  rampMs = now;
  rampSisi(kiri);
  rampSisi(kanan);
  if (now - mulaiMs >= durasi && kiri.duty == 0 && kanan.duty == 0) {
    enable(false);
    bergerak = false;
    jedaMs = now;
    Serial.println("  berhenti");
  }
}

void perbaruiUrutan() {
  if (langkah < 0 || bergerak || millis() - jedaMs < 1000) return;
  if (langkah >= JML_LANGKAH) {
    langkah = -1;
    Serial.println("Uji otomatis selesai.");
    return;
  }
  const Langkah &l = URUTAN[langkah];
  Serial.printf("[%d/%d] ", langkah + 1, JML_LANGKAH);
  langkah++;
  gerak(l.nama, l.ki, l.ka);
}

// ---------- perintah serial ----------
void status() {
  Serial.printf("Kecepatan %d%% | durasi %lu ms | balik kiri: %s | balik kanan: %s\n",
                persen, (unsigned long)durasi, BALIK_KIRI ? "ya" : "tidak", BALIK_KANAN ? "ya" : "tidak");
}

void bantuan() {
  Serial.println();
  Serial.println("=== UJI MOTOR SUMOBOT 4WD ===");
  Serial.println("1 / 2  : sisi KIRI maju / mundur");
  Serial.println("3 / 4  : sisi KANAN maju / mundur");
  Serial.println("w / s  : maju / mundur");
  Serial.println("a / d  : putar kiri / putar kanan");
  Serial.println("t      : uji otomatis, 8 langkah");
  Serial.println("x      : BERHENTI seketika");
  Serial.println("v40    : kecepatan 40% (5-100)");
  Serial.println("m2000  : durasi 2000 ms (100-10000)");
  Serial.println("bk/bn  : balik arah sisi kiri / kanan");
  Serial.println("?      : bantuan dan status");
  status();
}

void jalankan(String p) {
  p.trim();
  p.toLowerCase();
  if (p.length() == 0) return;

  char c = p[0];
  bool satuHuruf = (p.length() == 1);
  if (c == '?' && satuHuruf) { bantuan(); return; }

  // Perintah selain bantuan menghentikan uji otomatis yang sedang berjalan.
  langkah = -1;

  if (satuHuruf) {
    switch (c) {
      case '1': gerak("sisi KIRI maju",    1,  0); return;
      case '2': gerak("sisi KIRI mundur", -1,  0); return;
      case '3': gerak("sisi KANAN maju",   0,  1); return;
      case '4': gerak("sisi KANAN mundur", 0, -1); return;
      case 'w': gerak("MAJU",              1,  1); return;
      case 's': gerak("MUNDUR",           -1, -1); return;
      case 'a': gerak("PUTAR KIRI",       -1,  1); return;
      case 'd': gerak("PUTAR KANAN",       1, -1); return;
      case 't':
        berhentiSeketika();
        langkah = 0;
        jedaMs = millis();
        Serial.println("Uji otomatis mulai. Kirim x untuk berhenti.");
        return;
    }
  }

  // Pengaturan hanya diubah saat motor diam.
  berhentiSeketika();
  if (p == "bk") { BALIK_KIRI = !BALIK_KIRI;   status(); return; }
  if (p == "bn") { BALIK_KANAN = !BALIK_KANAN; status(); return; }
  if ((c == 'v' || c == 'm') && p.length() > 1) {
    String angka = p.substring(1);
    angka.trim();
    if (angka.length() > 0 && isDigit(angka[0])) {
      long n = angka.toInt();
      if (c == 'v') persen = constrain(n, 5L, (long)MAKS_PERSEN);
      else          durasi = constrain(n, 100L, (long)MAKS_DURASI);
      status();
      return;
    }
  }
  Serial.printf("Perintah \"%s\" tidak dikenal. Motor dihentikan. Kirim ? untuk bantuan.\n", p.c_str());
}

void bacaSerial() {
  static String buf;
  static uint32_t terakhir = 0;
  while (Serial.available()) {
    char c = Serial.read();
    terakhir = millis();
    if (c == 'x' || c == 'X') {        // berhenti tanpa menunggu Enter
      berhentiSeketika();
      langkah = -1;
      buf = "";
      Serial.println("!! BERHENTI");
    } else if (c == '\n' || c == '\r') {
      jalankan(buf);
      buf = "";
    } else if (buf.length() < 16) {
      buf += c;
    }
  }
  // Tetap bekerja bila Serial Monitor diatur "No Line Ending".
  if (buf.length() > 0 && millis() - terakhir > 100) {
    jalankan(buf);
    buf = "";
  }
}

void setup() {
  // Driver dimatikan sebelum hal lain.
  pinMode(kiri.pinEN, OUTPUT);
  pinMode(kanan.pinEN, OUTPUT);
  enable(false);

  Serial.begin(115200);
  delay(300);

  siapkanPwm(kiri.pinR, kiri.chR);
  siapkanPwm(kiri.pinL, kiri.chL);
  siapkanPwm(kanan.pinR, kanan.chR);
  siapkanPwm(kanan.pinL, kanan.chL);
  berhentiSeketika();

  if (esp_reset_reason() == ESP_RST_BROWNOUT)
    Serial.println("\nPERINGATAN: ESP32 baru saja reset karena tegangan 5V turun (brownout).");
  bantuan();
}

void loop() {
  bacaSerial();
  perbaruiMotor();
  perbaruiUrutan();
}
