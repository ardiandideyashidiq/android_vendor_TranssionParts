# AGENTS.md — `vendor/TranssionParts`

Panduan singkat untuk agen AI maupun kontributor yang bekerja pada `vendor/TranssionParts`.

## 1. Tujuan & Struktur

Repo modular *self-contained* untuk komponen generik perangkat MediaTek / Transsion (Infinix, Tecno, Itel) tanpa menambah dependensi eksternal:

```text
vendor/TranssionParts/
├── Android.bp                  # soong_namespace {}
├── BoardConfigParts.mk         # BOARD_VENDOR_SEPOLICY_DIRS
├── aidl/usb/                   # Source-built AIDL IUsb v3 (extcon backend, kernel 4.19)
├── dmf_disable/                # Service oneshot AT+EDMFAPP=21001,0,0 (fix deep sleep)
├── kpoc_charger/               # Offline charger C11 murni (DRM/fb0, logo.bin 61-slot, epoll)
├── MtkBandLock/                # App FOSS Band Lock (zero new lib, rootless via LocalSocket)
│   ├── Android.bp
│   ├── AndroidManifest.xml     # hidden launcher, secret codes 3646633 / 9646633
│   ├── helper/                 # mtk_atci_daemon (libc only, allowlisted AT+EPBSE / AT+ESUO)
│   ├── res/                    # Day/Night flat UI, layout & layout-land, dynamic chips
│   └── src/com/mtk/bandlock/   # MainActivity, EpbseCodec, AtciClient, SecretCodeReceiver
├── PowerOffAlarmBridge/        # Bridge ACTION_NEXT_ALARM_CLOCK_CHANGED -> PowerOffAlarm
│   ├── Android.bp              # system_ext_specific, privileged, platform cert
│   ├── AndroidManifest.xml     # android.uid.system, directBootAware, exported=false
│   └── src/org/lineageos/poweroffalarm/bridge/NextAlarmReceiver.java
├── shims/                      # fingerprint.fpsensor, libfp_log_shim, libtinyalsa_mtk_shim
├── TranssionCamera/            # Stock TranssionCamera APK (LFS)
└── sepolicy/vendor/            # SELinux minimal untuk semua modul di atas
```

## 2. Integrasi ke Device Tree

- Di `BoardConfig.mk`:
  ```makefile
  -include vendor/TranssionParts/BoardConfigParts.mk
  ```
- Di `device.mk` (daftarkan namespace dan pilih modul yang dibutuhkan via `PRODUCT_PACKAGES`):
  ```makefile
  PRODUCT_SOONG_NAMESPACES += \
      vendor/TranssionParts

  PRODUCT_PACKAGES += \
      mtk_atci_daemon \
      MtkBandLock
  ```

## 3. Aturan Keras

- **Zero new libs.** `MtkBandLock` dan `PowerOffAlarmBridge` hanya memakai Android SDK standar (tanpa AndroidX, Kotlin stdlib, atau Jetpack Compose). Helper native (`mtk_atci_daemon`, `x670_dmf_disable`, `kpoc_charger`) hanya link `libc` / `liblog` (dan `libz` untuk `kpoc_charger`).
- **Rootless & allowlist ketat.** `MtkBandLock` berbicara lewat `android.net.LocalSocket` ke `/dev/socket/mtk_bandlock` (bukan `exec` binary `/vendor/bin/` dari app `system_ext`). `mtk_atci_daemon` wajib mempertahankan allowlist hanya untuk `AT+EPBSE=?`, `AT+EPBSE?`, `AT+EPBSE=<angka,koma>`, `AT+ESUO=4`, dan `AT+ESUO=5`.
- **Frekuensi standar 3GPP.** `AT+EPBSE=?` hanya mengembalikan bitmask nomor band; label MHz di `EpbseCodec.java` mengikuti standar 3GPP TS 25.101 (UMTS) & TS 36.101 (LTE) dengan fallback ke `B<nomor>`.
- **Jangan simpan data sensitif.** Hindari hardcoded path PC lokal, username, serial perangkat, atau key di repo.
- **Jangan pakai `Android.mk`.** Semua modul memakai pure `Android.bp` di dalam `soong_namespace`.

## 4. Uji Cepat `MtkBandLock` Tanpa Soong

- Toolchain: `aapt2` + `javac --release 11` + `d8` + `zipalign` + `apksigner` (`android.jar` publik).
- Pada instalasi standalone (`/data/app/`), Android memblokir `android:sharedUserId="android.uid.system"` (hapus hanya di salinan sementara `/tmp/` saat uji ADB) dan memblokir `startActivity` dari background receiver (`BAL_BLOCK`). Saat di-preload di `/system_ext/priv-app/` melalui build ROM penuh, `SecretCodeReceiver` (`*#*#3646633#*#*` / `*#*#9646633#*#*`) otomatis mendapat pengecualian BAL.
- Validasi pra-build:
  - `xmllint --noout` untuk semua XML manifest/layout/values/drawable.
  - `host_init_verifier` untuk semua file `.rc` (`aidl/usb/`, `dmf_disable/`, `kpoc_charger/`, `MtkBandLock/helper/`).
  - Cek UI & rotasi portrait/landscape dengan `android layout` dan `android screen capture`.

## 5. Konvensi Commit

- Satu perubahan logis = satu commit ringkas.
- Jangan meninggalkan artefak build sementara (`/tmp/`) atau salinan uji root di dalam repo.
