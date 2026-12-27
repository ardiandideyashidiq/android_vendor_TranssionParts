#
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#

TRANSSION_PARTS_PATH := vendor/TranssionParts

# Soong namespace
PRODUCT_SOONG_NAMESPACES += \
    $(TRANSSION_PARTS_PATH)

# Legacy MediaTek AIDL IUsb v3 (extcon backend for 4.19 kernels)
PRODUCT_PACKAGES += \
    android.hardware.usb-service.mediatek-legacy

# Disable Transsion DMF 21001 LTE RRC URC telemetry at boot
PRODUCT_PACKAGES += \
    x670_dmf_disable

# FOSS MediaTek Band Lock (rootless, zero external libs)
PRODUCT_PACKAGES += \
    mtk_atci_daemon \
    MtkBandLock

# Compatibility shims (MediaTek audio & Fpsensor fingerprint)
PRODUCT_PACKAGES += \
    fingerprint.fpsensor \
    libfp_log_shim \
    libtinyalsa_mtk_shim
