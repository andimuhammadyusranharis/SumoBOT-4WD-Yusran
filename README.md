# SumoBot 4WD

Firmware robot sumo RC kelas 1 kg dengan ESP32, dikendalikan stik PS3 lewat Bluetooth. Robot memakai empat motor DC dan dua driver BTS7960.

## Isi repo

| Folder | Isi |
|---|---|
| [`SumoBot_PS3`](SumoBot_PS3) | Program utama, kendali dengan stik PS3 |
| [`Uji_Motor_Serial`](Uji_Motor_Serial) | Uji motor lewat Serial Monitor, tanpa stik |

Library PS3 yang sudah disesuaikan ada di [`SumoBot_PS3/src/ps3host`](SumoBot_PS3/src/ps3host), jadi tidak perlu memasang library tambahan.

## Perangkat keras

- ESP32 DevKit 38-pin
- 2x BTS7960 (IBT-2)
- 4x motor JGA25-370 12 V 280 RPM, dua motor per sisi diparalel
- Step-down LM2596S 5 V untuk ESP32 dan logika driver
- Baterai LiPo 3S 11,1 V 1600 mAh
- Stik PS3 (DualShock 3)

### Pin ESP32

| Sisi | RPWM | LPWM | R_EN + L_EN |
|---|---|---|---|
| Kiri | IO26 | IO27 | IO25 |
| Kanan | IO12 | IO13 | IO14 |

LED bawaan di IO2 menyala saat stik tersambung dan datanya masuk.

> IO12 menentukan tegangan flash saat ESP32 menyala, jadi harus LOW ketika boot. Rangkaian ini memakai resistor pull-down 10k di IO12, IO14, dan IO25.

## Cara memasang

1. Pasang board **esp32 by Espressif Systems** di Arduino IDE. Firmware dibuat untuk versi **4.0.0**.
2. Unduh repo ini, lalu buka `SumoBot_PS3/SumoBot_PS3.ino`.
3. Pilih board **ESP32 Dev Module** dan port yang sesuai, lalu upload.
4. Buka Serial Monitor pada 115200 baud dan catat alamat Bluetooth ESP32.
5. Sambungkan stik ke komputer dengan kabel USB, lalu tulis alamat itu ke stik dengan SixaxisPairTool.
6. Cabut kabel USB dan tekan tombol PS.

Kalau alamat di stik tidak ingin diubah, isi `MAC_BT` di sketch dengan alamat yang sudah tersimpan di stik.

Untuk robot yang baru dirakit, jalankan `Uji_Motor_Serial` lebih dulu dengan roda terangkat. Kirim `?` di Serial Monitor untuk melihat daftar perintah.

## Kendali

| Tombol | Fungsi |
|---|---|
| START | Mengaktifkan motor, kedua analog harus di tengah |
| Analog kiri atas/bawah | Maju / mundur |
| Analog kanan kiri/kanan | Belok / putar di tempat |
| R1 ditahan | Tenaga 100% |
| L1 ditahan | Tenaga 30% |
| X atau SELECT | Berhenti seketika, tekan START untuk aktif lagi |

Tanpa R1 atau L1, tenaga motor 60%.

### Pengaman

- Data stik hilang lebih dari 300 ms: motor berhenti.
- Koneksi putus: motor nonaktif sampai START ditekan lagi.

## Setelan

Semua ada di bagian `SETELAN` pada `SumoBot_PS3.ino`.

| Nama | Bawaan | Fungsi |
|---|---|---|
| `PERSEN_NORMAL` | 60 | Tenaga tanpa tombol |
| `PERSEN_PENUH` | 100 | Tenaga saat R1 ditahan |
| `PERSEN_PELAN` | 30 | Tenaga saat L1 ditahan |
| `PERSEN_BELOK` | 70 | Kepekaan belok |
| `ZONA_MATI` | 15 | Batas analog dianggap di tengah |
| `NAIK_RAMP` / `TURUN_RAMP` | 5 / 15 | Kehalusan menambah / mengurangi tenaga |
| `BALIK_KIRI` / `BALIK_KANAN` | `false` | Ubah ke `true` bila sisi itu berputar terbalik |

## Kalau stik tidak tersambung

Lihat pesan `[BT]` di Serial Monitor. Sambungan yang berhasil melewati tahap 1/4 sampai 4/4.

| Yang terlihat | Yang diperiksa |
|---|---|
| Hanya "Menunggu stik" | Alamat di stik belum sama dengan alamat ESP32, atau baterai stik habis |
| Berhenti sebelum 4/4 | Catat kode `sebab` pada pesan "Perangkat terputus" |
| Peringatan brownout | Suplai 5 V ke ESP32 turun |

## Kredit

`ps3host` berasal dari [esp32-ps3](https://github.com/jvpernis/esp32-ps3) karya Jeffrey van Pernis, melalui fork Rin Iwai versi 1.1.1-idf5.4. Daftar perubahannya ada di [`BACA_SAYA.md`](SumoBot_PS3/src/ps3host/BACA_SAYA.md). Sebagian file header berasal dari Broadcom dengan lisensi Apache 2.0.
