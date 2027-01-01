// SPDX-License-Identifier: GPL-2.0-or-later
import app.pocketspectra.rtty.HfPacketDecoder;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * HfPacketDecoder on audio (48 kHz float32) against the frames sent (a line of hex digits each).
 * usage: HfPacketTest audio.f32 frames.txt [min=share of the frames, default 1]
 * A frame that was not sent, or one that came twice, is always an error.
 */
public class HfPacketTest {
    public static void main(String[] a) throws Exception {
        double min = a.length > 2 ? Double.parseDouble(a[2].substring(a[2].indexOf('=') + 1)) : 1;
        ByteBuffer b = ByteBuffer.wrap(Files.readAllBytes(Path.of(a[0]))).order(ByteOrder.LITTLE_ENDIAN);
        float[] x = new float[b.remaining() / 4];
        b.asFloatBuffer().get(x);
        List<String> sent = new ArrayList<>(Files.readAllLines(Path.of(a[1])));
        int n = sent.size(), got = 0, wrong = 0;
        HfPacketDecoder d = new HfPacketDecoder(48000);
        for (int i = 0; i < x.length; i += 4096) {
            d.process(x, i, Math.min(4096, x.length - i));
            for (byte[] f : d.takeFrames()) {
                StringBuilder s = new StringBuilder();
                for (byte o : f) s.append(String.format("%02x", o & 0xFF));
                if (sent.remove(s.toString())) got++; else wrong++;
            }
        }
        boolean ok = wrong == 0 && got >= min * n;
        System.out.printf(Locale.ROOT, "%s %d von %d Rahmen, %d falsche oder doppelte%n", ok ? "OK  " : "FAIL", got, n, wrong);
        System.exit(ok ? 0 : 1);
    }
}
