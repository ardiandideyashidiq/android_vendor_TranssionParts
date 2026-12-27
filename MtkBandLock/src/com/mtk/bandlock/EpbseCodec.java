package com.mtk.bandlock;

import java.util.ArrayList;
import java.util.List;

/**
 * Encodes and decodes MediaTek AT+EPBSE decimal bitmasks:
 *   +EPBSE: <gsm>,<umts>,<lte_1_32>,<lte_33_64>[,<lte_65_96>,...,<lte_225_256>]
 */
public final class EpbseCodec {
    public static final int INDEX_GSM = 0;
    public static final int INDEX_UMTS = 1;
    public static final int INDEX_LTE_START = 2;
    public static final int MAX_FIELDS = 10;

    public static final int[] GSM_BITS = {1, 3, 4, 7};
    public static final String[] GSM_LABELS = {"EGSM 900", "DCS 1800", "PCS 1900", "GSM 850"};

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
                out.add(new BandEntry(INDEX_GSM, bit, GSM_LABELS[i]));
            }
        }
        return out;
    }

    public static List<BandEntry> listSupportedUmts(long mask) {
        List<BandEntry> out = new ArrayList<>();
        for (int bit = 0; bit < 16; bit++) {
            if ((mask & (1L << bit)) != 0) {
                out.add(new BandEntry(INDEX_UMTS, bit, "WCDMA Band " + (bit + 1)));
            }
        }
        return out;
    }

    public static List<BandEntry> listSupportedLte(long[] values) {
        List<BandEntry> out = new ArrayList<>();
        for (int i = INDEX_LTE_START; i < values.length; i++) {
            for (int bit = 0; bit < 32; bit++) {
                if ((values[i] & (1L << bit)) != 0) {
                    int bandNum = ((i - INDEX_LTE_START) * 32) + bit + 1;
                    out.add(new BandEntry(i, bit, "LTE Band " + bandNum));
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

    public static final class BandEntry {
        public final int index;
        public final int bit;
        public final String label;

        public BandEntry(int index, int bit, String label) {
            this.index = index;
            this.bit = bit;
            this.label = label;
        }
    }
}
