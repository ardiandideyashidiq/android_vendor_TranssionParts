package com.mtk.bandlock;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Invokes /vendor/bin/mtk_atci_cli (via su when running as an unprivileged app)
 * to send AT commands to /dev/socket/rild-atci.
 */
public final class AtciClient {
    private static final String HELPER_BIN = "/vendor/bin/mtk_atci_cli";

    private AtciClient() {}

    public static String sendCommands(String... commands) throws Exception {
        List<String> args = new ArrayList<>();
        args.add(HELPER_BIN);
        args.addAll(Arrays.asList(commands));

        Process process = new ProcessBuilder(args)
                .redirectErrorStream(true)
                .start();

        StringBuilder out = new StringBuilder();
        try (BufferedReader br = new BufferedReader(
                new InputStreamReader(process.getInputStream(), StandardCharsets.UTF_8))) {
            String line;
            while ((line = br.readLine()) != null) {
                out.append(line).append('\n');
            }
        }
        int exit = process.waitFor();
        if (exit != 0) {
            throw new IllegalStateException("mtk_atci_cli exit=" + exit + ": " + out);
        }
        return out.toString();
    }

    /** Switches active SIM channel on MediaTek ATCI (4 = SIM1, 5 = SIM2). */
    public static String selectSimCommand(int simIndex) {
        return simIndex == 1 ? "AT+ESUO=5" : "AT+ESUO=4";
    }
}
