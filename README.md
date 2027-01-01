# vendor/TranssionParts

Self-contained, zero-new-lib components for MediaTek / Transsion (Infinix, Tecno, Itel) Android builds.

## Contents

- **`aidl/usb/`** — Source-built AIDL `IUsb` v3 (`extcon` backend for kernel 4.19).
- **`dmf_disable/`** — One-shot boot service sending `AT+EDMFAPP=21001,0,0` to `/dev/socket/rild-atci` to stop Transsion DMF LTE RRC URC spam and restore deep sleep.
- **`kpoc_charger/`** — Clean C11 offline charger (`DRM` dumb buffer + `fb0` fallback, MTK `logo.bin` A/B 61-slot parser, `epoll` + uevent + `KEY_POWER`, `/metadata/kpoc.log`). Links only `libc`, `liblog`, and `libz`.
- **`MtkBandLock/`** — Rootless FOSS Band Lock app (pure Android SDK, hidden launcher icon, opened via `*#*#3646633#*#*` or `*#*#9646633#*#*`). Talks over `/dev/socket/mtk_bandlock` to the allowlisted `mtk_atci_daemon` (`libc` only).
- **`PowerOffAlarmBridge/`** — Direct-boot-aware system bridge listening to `ACTION_NEXT_ALARM_CLOCK_CHANGED` (`LOCKED_BOOT_COMPLETED`, `TIME_SET`, `TIMEZONE_CHANGED`) and forwarding `SET_ALARM`/`CANCEL_ALARM` to `com.qualcomm.qti.poweroffalarm`, so Google Clock and other alarm apps work with `PowerOffAlarm` without framework patches.
- **`shims/`** — `fingerprint.fpsensor`, `libfp_log_shim`, and `libtinyalsa_mtk_shim`.
- **`TranssionCamera/`** — Stock Transsion camera APK (Git LFS) installed as a platform-signed `system_ext` app.
- **`sepolicy/vendor/`** — Minimal vendor SELinux rules for the modules above.

## Integration

In `BoardConfig.mk`:
```makefile
-include vendor/TranssionParts/BoardConfigParts.mk
```

In `device.mk` (only list the modules your device needs):
```makefile
PRODUCT_SOONG_NAMESPACES += \
    vendor/TranssionParts

PRODUCT_PACKAGES += \
    mtk_atci_daemon \
    MtkBandLock
```

Available modules: `android.hardware.usb-service.mediatek-legacy`, `x670_dmf_disable`, `kpoc_charger`, `mtk_atci_daemon`, `MtkBandLock`, `PowerOffAlarmBridge`, `TranssionCamera`, `fingerprint.fpsensor`, `libfp_log_shim`, `libtinyalsa_mtk_shim`.

## Notes

- All modules use pure `Android.bp` inside a `soong_namespace`; devices opt in explicitly via `PRODUCT_SOONG_NAMESPACES` and `PRODUCT_PACKAGES`.
