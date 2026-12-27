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

In `device.mk`:
```makefile
$(call inherit-product-if-exists, vendor/TranssionParts/parts.mk)
```

## Notes

- All modules use pure `Android.bp` inside a `soong_namespace`.
- `MtkBandLock` uses 3GPP TS 25.101 / TS 36.101 nominal frequencies alongside `AT+EPBSE=?` bitmasks, supports Day/Night themes, accordion cards, and responsive portrait/landscape layouts.
