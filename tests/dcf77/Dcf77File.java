// SPDX-License-Identifier: GPL-2.0-or-later
// Replays recordings through the app's Dcf77Decoder and prints every decoded minute.
//   java Dcf77File <file.wav>                 audio with the carrier as a tone (16 bit or float, mono;
//                                             the rate must be a multiple of 1000 Hz), tone found by FFT
//   java Dcf77File logic <rate> <bit> < raw   logic samples of a receiver module's pulse output (one
//                                             byte per sample, e.g. sigrok's logic-1): the pulses key a
//                                             synthetic 700 Hz tone down to 15 %
// Unlike the stick, a recording has passed someone else's receiver (and its AGC, or a module's own
// pulse detector): this checks the second clock, framing and time code on real timing, not the RF part.
import app.pocketspectra.timecode.Dcf77Decoder;
import java.io.BufferedInputStream;
import java.io.DataInputStream;
import java.io.EOFException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.Locale;

public class Dcf77File {
    static int printed;

    static void report(Dcf77Decoder d, int rate) {
        for (Dcf77Decoder.Decoded m : d.takeMinutes()) {
            System.out.printf(Locale.ROOT, "%8.1f s  %s %s%n", m.startSample / (double) rate, m.confirmed ? "bestätigt  " : "unbestätigt", m.minute);
            printed++;
        }
    }

    public static void main(String[] a) throws Exception {
        if (a[0].equals("logic")) {
            logic(Long.parseLong(a[1]), Integer.parseInt(a[2]));
            return;
        }
        ByteBuffer b = ByteBuffer.wrap(Files.readAllBytes(Paths.get(a[0]))).order(ByteOrder.LITTLE_ENDIAN);
        b.position(12);
        int rate = 0, bits = 0, fmt = 0, ch = 0;
        float[] x = null;
        while (b.remaining() >= 8) {
            int id = b.getInt(), len = b.getInt(), next = b.position() + len + (len & 1);
            if (id == 0x20746d66) {  // "fmt "
                fmt = b.getShort();
                ch = b.getShort();
                rate = b.getInt();
                b.getInt();
                b.getShort();
                bits = b.getShort();
            } else if (id == 0x61746164) {  // "data"
                int n = len / (bits / 8) / ch;
                x = new float[n];
                for (int i = 0; i < n; i++) {
                    x[i] = fmt == 3 ? b.getFloat() : b.getShort() / 32768f;
                    for (int c = 1; c < ch; c++) if (fmt == 3) b.getFloat(); else b.getShort();
                }
            }
            b.position(Math.min(next, b.limit()));
        }
        if (x == null || rate % 1000 != 0) throw new IllegalArgumentException("WAV: Rate " + rate);
        double tone = findTone(x, rate);
        System.out.printf(Locale.ROOT, "%s: %d Hz, %.0f s, Ton bei %.1f Hz%n", a[0], rate, x.length / (double) rate, tone);
        Dcf77Decoder d = new Dcf77Decoder(rate, tone);
        for (int i = 0; i < x.length; i += 4096) {
            d.process(x, i, Math.min(4096, x.length - i));
            report(d, rate);
        }
        if (printed == 0) System.out.println("keine Minute dekodiert");
    }

    /** Strongest spectral line between 100 Hz and min(4 kHz, rate/2) in the first 20 s. */
    static double findTone(float[] x, int rate) {
        int n = 1;
        while (n * 2 <= Math.min(x.length, 20 * rate)) n *= 2;
        double best = 0, bestHz = 700;
        for (double hz = 100; hz < Math.min(4000, rate / 2.0); hz += 0.5) {  // Goertzel scan, 0.5 Hz
            double w = 2 * Math.PI * hz / rate, c = 2 * Math.cos(w), s1 = 0, s2 = 0;
            for (int i = 0; i < n; i += 1) {
                double s = x[i] + c * s1 - s2;
                s2 = s1;
                s1 = s;
            }
            double p = s1 * s1 + s2 * s2 - c * s1 * s2;
            if (p > best) { best = p; bestHz = hz; }
        }
        return bestHz;
    }

    static void logic(long inRate, int bit) throws Exception {
        final int rate = 8000;
        final long step = inRate / rate;
        InputStream in = new BufferedInputStream(System.in, 1 << 20);
        // first 20 s decide which level is the pulse (the reduced carrier is the rarer state)
        int pre = 20 * rate;
        boolean[] lv = new boolean[pre];
        byte[] buf = new byte[1 << 16];
        long k = 0;
        int got = 0, highs = 0;
        float[] out = new float[rate];
        int fill = 0;
        Dcf77Decoder d = new Dcf77Decoder(rate, 700);
        double ph = 0, w = 2 * Math.PI * 700 / rate;
        Boolean pulseHigh = null;
        int n;
        while ((n = in.read(buf)) > 0) {
            for (int i = 0; i < n; i++, k++) {
                if (k % step != 0) continue;
                boolean high = ((buf[i] >> bit) & 1) != 0;
                if (pulseHigh == null) {
                    lv[got++] = high;
                    if (high) highs++;
                    if (got < pre) continue;
                    pulseHigh = highs < pre / 2;
                    for (int j = 0; j < pre; j++) {
                        out[fill++] = (float) ((lv[j] == pulseHigh ? 0.15 : 1) * Math.cos(ph));
                        ph += w;
                        if (fill == rate) { d.process(out, 0, fill); fill = 0; report(d, rate); }
                    }
                    continue;
                }
                out[fill++] = (float) ((high == pulseHigh ? 0.15 : 1) * Math.cos(ph));
                ph += w;
                if (ph > 2 * Math.PI) ph -= 2 * Math.PI;
                if (fill == rate) { d.process(out, 0, fill); fill = 0; report(d, rate); }
            }
        }
        d.process(out, 0, fill);
        report(d, rate);
        System.out.printf(Locale.ROOT, "%.0f s gelesen, Impuls = %s%n", k / (double) inRate, pulseHigh == null ? "?" : pulseHigh ? "high" : "low");
        if (printed == 0) System.out.println("keine Minute dekodiert");
    }
}
