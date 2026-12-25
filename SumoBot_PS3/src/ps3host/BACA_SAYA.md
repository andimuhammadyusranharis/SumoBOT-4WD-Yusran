# ps3host

Salinan "Fork of PS3 Controller Host" 1.1.1-idf5.4 (Jeffrey van Pernis, fork Rin Iwai,
https://github.com/eyr1n/esp32-ps3) yang diperbaiki untuk core ESP32 4.0.0 (ESP-IDF 6.1).
Library di folder Arduino tidak diubah dan tidak dipakai oleh sketch ini.

Perubahan, ditandai `[SumoBot]` di kode:
1. `esp_spp_init` dan `esp_bt_dev_set_device_name` diganti; keduanya dihapus di ESP-IDF 6.
2. Memori Bluetooth Classic didaftarkan supaya tidak dilepas core saat boot.
3. Putusnya koneksi dijawab dan dilaporkan; versi asli membiarkan `isConnected()` tetap true.
4. CID L2CAP dicatat per koneksi, tidak dianggap selalu 0x40/0x41, supaya sambung ulang aman.
5. Hanya laporan input lengkap (0xA1 0x01, minimal 50 byte) yang dibaca.
6. ID layanan keamanan digeser ke 54 karena 51-53 dipakai ESP-IDF 6.
7. Include disesuaikan supaya bisa dikompilasi dari folder sketch.
8. Kait diagnosa `ps3_diag()` melaporkan tahap koneksi ke sketch.
9. Mode keamanan Bluedroid diset ke SERVICE (`btm_sec_init(2)`) supaya stik tiruan yang mengaku mendukung SSP
   tidak diputus setelah 2 detik (sebab 0x116).
