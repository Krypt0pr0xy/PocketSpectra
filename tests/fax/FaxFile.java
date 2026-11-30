// Replay tool: decodes a recording of radiofax audio (WAV, or 48 kHz float32) with the app's
// FaxDecoder and writes every picture as PGM. Recordings are not part of the repository.
// Usage: java FaxFile <in.wav|in.f32> <out-prefix> [now] [phase=<samples>] [slant=<ppm>]
//   now    start a picture at the first sample, as "Jetzt starten" does (no start tone needed)
//   phase  left edge, 0..1809;  slant  clock error to take out
import app.pocketspectra.apt.WavReader;
import app.pocketspectra.fax.FaxDecoder;
import app.pocketspectra.fax.FaxPicture;
import java.io.BufferedOutputStream;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import java.nio.file.Files;
import java.nio.file.Paths;

public class FaxFile {
    static final String[] STATE = {"wartet", "Startton, Phasenlage", "Bild"};
    static int phase, pictures;
    static double slant;

    static void write(FaxPicture p, String prefix, double seconds) throws Exception {
        int lines = p.lines(phase, slant), w = p.width();
        String name = prefix + "-" + ++pictures + ".pgm";
        int[] row = new int[w];
        try (OutputStream o = new BufferedOutputStream(new FileOutputStream(name))) {
            o.write(("P5\n" + w + " " + lines + "\n255\n").getBytes());
            for (int y = 0; y < lines; y++) {
                p.render(row, y, 1, phase, slant, 1);
                for (int v : row) o.write(v & 255);
            }
        }
        System.out.printf("%7.1f s  Bild %d: %d x %d, IOC %d, %s, Ablage %+.0f Hz -> %s%n", seconds, pictures, w, lines, p.ioc,
            p.manual ? "von Hand" : "automatisch", p.offsetHz(), name);
    }

    public static void main(String[] a) throws Exception {
        boolean now = false;
        for (int i = 2; i < a.length; i++) {
            if (a[i].equals("now")) now = true;
            else if (a[i].startsWith("phase=")) phase = Integer.parseInt(a[i].substring(6));
            else if (a[i].startsWith("slant=")) slant = Double.parseDouble(a[i].substring(6));
        }
        float[] s;
        double rate = 48000;
        if (a[0].endsWith(".wav")) {
            try (WavReader w = new WavReader(new FileInputStream(a[0]))) {
                rate = w.sampleRate;
                s = new float[(int) Math.min(Integer.MAX_VALUE - 16, Files.size(Paths.get(a[0])) / Math.max(1, w.channels * w.bits / 8))];
                float[] buf = new float[4096];
                int n, total = 0;
                while ((n = w.read(buf)) > 0 && total + n <= s.length) {
                    System.arraycopy(buf, 0, s, total, n);
                    total += n;
                }
                s = java.util.Arrays.copyOf(s, total);
            }
        } else {
            FloatBuffer fb = ByteBuffer.wrap(Files.readAllBytes(Paths.get(a[0]))).order(ByteOrder.LITTLE_ENDIAN).asFloatBuffer();
            s = new float[fb.remaining()];
            fb.get(s);
        }
        System.out.printf("%s: %.1f s bei %.0f Hz%n", a[0], s.length / rate, rate);
        FaxDecoder d = new FaxDecoder(rate);
        if (now) d.startNow();
        int state = d.state();
        for (int i = 0; i < s.length; i += 1024) {
            d.process(s, i, Math.min(1024, s.length - i));
            double t = (i + 1024) / rate;
            if (d.state() != state) {
                state = d.state();
                System.out.printf("%7.1f s  %s%n", t, STATE[state]);
            }
            FaxPicture p = d.takeFinished();
            if (p != null) write(p, a[1], t);
        }
        d.stopNow();  // the recording ends: keep what has come in
        FaxPicture p = d.takeFinished();
        if (p != null) write(p, a[1], s.length / rate);
        if (pictures == 0) System.out.println("kein Bild");
    }
}
