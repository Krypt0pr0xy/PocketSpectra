// SPDX-License-Identifier: GPL-2.0-or-later
// Host test: decodes the receiver's raw audio tap (48 kHz float32 on stdin) with the app's
// Dcf77Decoder and compares every decoded minute with what dcf77_rx sent.
// Usage: java Dcf77Test <expected.txt> [key=value ...]
//   min=<n>       at least n confirmed minutes (default 1)
//   expect=none   no minute may decode at all (noise, plain carrier)
//   offset=<Hz>   tuning error the carrier search must have found (±1 Hz)
//   table=1       one line "confirmed sent wrong_confirmed wrong_unconfirmed" (noise sweep)
// A confirmed minute is wrong if it was not sent or begins more than 30 ms away from where it
// was sent; the time counted on from the last confirmation must be within 30 ms at the end.
import app.pocketspectra.timecode.Dcf77Decoder;
import java.io.BufferedInputStream;
import java.io.DataInputStream;
import java.io.EOFException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

public class Dcf77Test {
    public static void main(String[] args) throws Exception {
        Map<String, String> o = new HashMap<>();
        for (int i = 1; i < args.length; i++) {
            String[] kv = args[i].split("=", 2);
            o.put(kv[0], kv[1]);
        }
        Dcf77Decoder d = new Dcf77Decoder();
        DataInputStream in = new DataInputStream(new BufferedInputStream(System.in, 1 << 16));
        byte[] raw = new byte[4 * 4800];
        float[] x = new float[4800];
        List<Dcf77Decoder.Decoded> all = new ArrayList<>();
        double offset = Double.NaN;
        while (true) {
            int n = in.read(raw);
            if (n <= 0) break;
            while (n % 4 != 0) {
                int m = in.read(raw, n, 4 - n % 4);
                if (m <= 0) throw new EOFException();
                n += m;
            }
            ByteBuffer.wrap(raw, 0, n).order(ByteOrder.LITTLE_ENDIAN).asFloatBuffer().get(x, 0, n / 4);
            d.process(x, 0, n / 4);
            if (d.carrier()) offset = d.offsetHz();
            all.addAll(d.takeMinutes());
        }
        // the transmitter writes the list before it sends, the decoder has read everything now
        Map<String, Long> sent = new HashMap<>();
        List<String> order = new ArrayList<>();
        for (String l : Files.readAllLines(Paths.get(args[0]))) {
            if (l.isEmpty()) continue;
            int sp = l.indexOf(' ');
            sent.put(l.substring(sp + 1), Long.parseLong(l.substring(0, sp)));
            order.add(l.substring(sp + 1));
        }
        int confirmed = 0, wrongC = 0, wrongU = 0;
        List<String> got = new ArrayList<>(), bad = new ArrayList<>();
        {
            for (Dcf77Decoder.Decoded m : all) {
                String s = m.minute.toString();
                Long at = sent.get(s);
                boolean right = at != null && Math.abs(m.startSample - at) <= 48 * 30;
                if (m.confirmed) confirmed++;
                if (!right) {
                    if (m.confirmed) wrongC++; else wrongU++;
                    bad.add((m.confirmed ? "bestätigt " : "unbestätigt ") + s + " bei " + m.startSample + (at != null ? " (gesendet bei " + at + ")" : " (nicht gesendet)"));
                }
                got.add((m.confirmed ? "" : "(") + s.substring(11, 16) + (m.confirmed ? "" : ")"));
            }
        }
        // the clock counted on from the last confirmation, against the sent minutes
        String clock = "";
        boolean clockOk = true;
        long t = d.timeAtSample(d.samples());
        if (t != Long.MIN_VALUE) {
            String lastLabel = null;
            for (String s : order) if (sent.get(s) <= d.samples()) lastLabel = s;
            if (lastLabel != null) {
                long want = utc(lastLabel) + (d.samples() - sent.get(lastLabel)) / 48;
                long err = t - want;
                clockOk = Math.abs(err) <= 30;
                clock = String.format(Locale.ROOT, ", Uhr am Ende %+d ms", err);
            }
        }
        if (o.containsKey("table")) {
            System.out.printf(Locale.ROOT, "%d %d %d %d%n", confirmed, order.size(), wrongC, wrongU);
            return;
        }
        boolean ok = wrongC == 0 && clockOk;
        String what;
        if (o.getOrDefault("expect", "").equals("none")) {
            ok &= got.isEmpty();
            what = String.format(Locale.ROOT, "%d Minuten dekodiert in %.0f s (keine erwartet)%s", got.size(), d.samples() / 48000.0,
                got.isEmpty() ? "" : ": " + String.join(" ", got));
        } else {
            int min = Integer.parseInt(o.getOrDefault("min", "1"));
            ok &= confirmed >= min;
            what = String.format(Locale.ROOT, "%d von %d Minuten bestätigt (mindestens %d), %d falsch bestätigt, %d falsch unbestätigt%s: %s",
                confirmed, order.size(), min, wrongC, wrongU, clock, String.join(" ", got));
            if (o.containsKey("offset")) {
                double want = Double.parseDouble(o.get("offset"));
                what += String.format(Locale.ROOT, ", Ablage %+.1f Hz", offset);
                if (!(Math.abs(offset - want) <= 1)) ok = false;
            }
        }
        if (!bad.isEmpty()) what += "\n      " + String.join("\n      ", bad);
        System.out.println((ok ? "OK   " : "FAIL ") + what);
        System.exit(ok ? 0 : 1);
    }

    static long utc(String label) {  // "YYYY-MM-DD HH:MM CET|CEST ..."
        java.time.LocalDateTime t = java.time.LocalDateTime.parse(label.substring(0, 10) + "T" + label.substring(11, 16));
        return t.toEpochSecond(java.time.ZoneOffset.ofHours(label.startsWith("CEST", 17) ? 2 : 1)) * 1000;
    }
}
