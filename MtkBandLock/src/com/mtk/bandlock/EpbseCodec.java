package com.mtk.bandlock;

import java.util.ArrayList;
import java.util.List;

/**
 * Encodes and decodes MediaTek AT+EPBSE decimal bitmasks:
 *   +EPBSE: <gsm>,<umts>,<lte_1_32>,<lte_33_64>[,<lte_65_96>,...,<lte_225_256>]
 *
 * Frequency suffixes follow 3GPP TS 25.101 (UMTS) and TS 36.101 (LTE).
 */
public final class EpbseCodec {
    public static final int INDEX_GSM = 0;
    public static final int INDEX_UMTS = 1;
    public static final int INDEX_LTE_START = 2;
    public static final int MAX_FIELDS = 10;

    public static final int[] GSM_BITS = {1, 3, 4, 7};
    public static final String[] GSM_LABELS = {"EGSM", "DCS", "PCS", "GSM"};
    public static final String[] GSM_FREQS = {"900 MHz", "1800 MHz", "1900 MHz", "850 MHz"};

    private EpbseCodec() {}

    public static long[] parseResponse(String raw) {
        if (raw == null) {
            return null;
        }
        int idx = raw.indexOf("+EPBSE:");
        if (idx < 0) {
            return null;
        }
        String line = raw.substring(idx + "+EPBSE:".length()).trim();
        int nl = line.indexOf('\n');
        if (nl >= 0) {
            line = line.substring(0, nl).trim();
        }
        String[] parts = line.split(",");
        if (parts.length < 4) {
            return null;
        }
        long[] values = new long[Math.min(parts.length, MAX_FIELDS)];
        for (int i = 0; i < values.length; i++) {
            try {
                values[i] = Long.parseUnsignedLong(parts[i].trim());
            } catch (NumberFormatException e) {
                values[i] = 0L;
            }
        }
        return values;
    }

    public static String buildSetCommand(long[] values) {
        StringBuilder sb = new StringBuilder("AT+EPBSE=");
        for (int i = 0; i < values.length; i++) {
            if (i > 0) {
                sb.append(',');
            }
            sb.append(Long.toUnsignedString(values[i]));
        }
        return sb.toString();
    }

    public static List<BandEntry> listSupportedGsm(long mask) {
        List<BandEntry> out = new ArrayList<>();
        for (int i = 0; i < GSM_BITS.length; i++) {
            int bit = GSM_BITS[i];
            if ((mask & (1L << bit)) != 0) {
                out.add(new BandEntry(INDEX_GSM, bit, GSM_LABELS[i], GSM_FREQS[i]));
            }
        }
        return out;
    }

    public static List<BandEntry> listSupportedUmts(long mask) {
        List<BandEntry> out = new ArrayList<>();
        for (int bit = 0; bit < 16; bit++) {
            if ((mask & (1L << bit)) != 0) {
                int band = bit + 1;
                out.add(new BandEntry(INDEX_UMTS, bit, "B" + band, umtsFreq(band)));
            }
        }
        return out;
    }

    public static List<BandEntry> listSupportedLte(long[] values) {
        List<BandEntry> out = new ArrayList<>();
        for (int i = INDEX_LTE_START; i < values.length; i++) {
            for (int bit = 0; bit < 32; bit++) {
                if ((values[i] & (1L << bit)) != 0) {
                    int band = ((i - INDEX_LTE_START) * 32) + bit + 1;
                    out.add(new BandEntry(i, bit, "B" + band, lteFreq(band)));
                }
            }
        }
        return out;
    }

    public static boolean hasAnyLte(long[] values) {
        for (int i = INDEX_LTE_START; i < values.length; i++) {
            if (values[i] != 0L) {
                return true;
            }
        }
        return false;
    }

    /** 3GPP TS 25.101 nominal operating band frequency. */
    private static String umtsFreq(int band) {
        switch (band) {
            case 1: return "2100 MHz";
            case 2: return "1900 MHz";
            case 3: return "1800 MHz";
            case 4: return "1700 MHz";
            case 5: return "850 MHz";
            case 6: return "800 MHz";
            case 7: return "2600 MHz";
            case 8: return "900 MHz";
            case 9: return "1700 MHz";
            case 11: return "1500 MHz";
            case 19: return "800 MHz";
            default: return "";
        }
    }

    /** 3GPP TS 36.101 nominal E-UTRA operating band frequency. */
    private static String lteFreq(int band) {
        switch (band) {
            case 1: return "2100 MHz";
            case 2: return "1900 MHz";
            case 3: return "1800 MHz";
            case 4: return "1700 MHz";
            case 5: return "850 MHz";
            case 7: return "2600 MHz";
            case 8: return "900 MHz";
            case 12:
            case 13:
            case 14:
            case 17: return "700 MHz";
            case 18:
            case 19: return "850 MHz";
            case 20: return "800 MHz";
            case 25: return "1900 MHz";
            case 26: return "850 MHz";
            case 28: return "700 MHz";
            case 32: return "1500 MHz";
            case 34: return "2000 MHz";
            case 38: return "2600 MHz";
            case 39: return "1900 MHz";
            case 40: return "2300 MHz";
            case 41: return "2500 MHz";
            case 42: return "3500 MHz";
            case 43: return "3700 MHz";
            case 66: return "1700 MHz";
            case 71: return "600 MHz";
            default: return "";
        }
    }

    public static final class BandEntry {
        public final int index;
        public final int bit;
        public final String label;
        public final String freq;

        public BandEntry(int index, int bit, String label, String freq) {
            this.index = index;
            this.bit = bit;
            this.label = label;
            this.freq = freq;
        }
    }
}
