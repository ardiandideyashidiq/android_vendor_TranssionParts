package com.mtk.bandlock;

import android.net.LocalSocket;
import android.net.LocalSocketAddress;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;

/**
 * Rootless client talking over /dev/socket/mtk_bandlock to vendor mtk_atci_daemon.
 * No exec, no root, zero external dependencies.
 */
public final class AtciClient {
    private static final String SOCKET_NAME = "mtk_bandlock";

    private AtciClient() {}

    public static String sendCommands(String... commands) throws Exception {
        StringBuilder req = new StringBuilder();
        for (String cmd : commands) {
            req.append(cmd).append('\n');
        }

        try (LocalSocket socket = new LocalSocket()) {
            socket.connect(new LocalSocketAddress(
                    SOCKET_NAME, LocalSocketAddress.Namespace.RESERVED));
            socket.setSoTimeout(5000);

            OutputStream out = socket.getOutputStream();
            out.write(req.toString().getBytes(StandardCharsets.UTF_8));
            out.flush();
            socket.shutdownOutput();

            InputStream in = socket.getInputStream();
            ByteArrayOutputStream baos = new ByteArrayOutputStream();
            byte[] buf = new byte[512];
            int n;
            while ((n = in.read(buf)) != -1) {
                baos.write(buf, 0, n);
            }

            String resp = baos.toString(StandardCharsets.UTF_8.name());
            if (resp.startsWith("ERROR:")) {
                throw new IllegalStateException(resp.trim());
            }
            return resp;
        }
    }

    /** Switches active SIM channel on MediaTek ATCI (4 = SIM1, 5 = SIM2). */
    public static String selectSimCommand(int simIndex) {
        return simIndex == 1 ? "AT+ESUO=5" : "AT+ESUO=4";
    }
}
