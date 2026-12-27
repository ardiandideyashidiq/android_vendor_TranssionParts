# vendor/TranssionParts

Self-contained, zero-new-lib components for MediaTek / Transsion (Infinix, Tecno, Itel) Android builds.

## Contents

- **`aidl/usb/`** — Source-built AIDL `IUsb` v3 (`extcon` backend for kernel 4.19).
- **`dmf_disable/`** — One-shot boot service sending `AT+EDMFAPP=21001,0,0` to `/dev/socket/rild-atci` to stop Transsion DMF LTE RRC URC spam and restore deep sleep.
- **`MtkBandLock/`** — Rootless FOSS Band Lock app (pure Android SDK, hidden launcher icon, opened via `*#*#3646633#*#*` or `*#*#9646633#*#*`). Talks over `/dev/socket/mtk_bandlock` to the allowlisted `mtk_atci_daemon` (`libc` only).
- **`shims/`** — `fingerprint.fpsensor`, `libfp_log_shim`, and `libtinyalsa_mtk_shim`.
- **`sepolicy/vendor/`** — Minimal vendor SELinux rules for the modules above.

## Integration

In `BoardConfig.mk`:
```makefile
-include vendor/TranssionParts/BoardConfigParts.mk
```

In `device.mk` (only list the modules your device needs):
```makefile
PRODUCT_PACKAGES += \
    mtk_atci_daemon \
    MtkBandLock

$(call inherit-product-if-exists, vendor/TranssionParts/parts.mk)
```

Available modules: `android.hardware.usb-service.mediatek-legacy`, `x670_dmf_disable`, `mtk_atci_daemon`, `MtkBandLock`, `fingerprint.fpsensor`, `libfp_log_shim`, `libtinyalsa_mtk_shim`.

## Notes

- All modules use pure `Android.bp` inside a `soong_namespace`.
- `parts.mk` only registers `PRODUCT_SOONG_NAMESPACES`; devices opt in explicitly via `PRODUCT_PACKAGES`.
