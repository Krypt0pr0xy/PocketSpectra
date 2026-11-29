// Host test: decodes an APT recording (WAV, or 48 kHz float32 from the radio path) with the app's
// AptDecoder and compares channel A/B with the reference pictures (correlation coefficient).
// Usage: java AptTest <input.wav|input.f32> <refA.pgm> <refB.pgm> [out.pgm]
import app.pocketspectra.apt.AptDecoder;
import app.pocketspectra.apt.WavReader;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import java.nio.file.Files;
import java.nio.file.Paths;

public class AptTest {
    static int[][] pgm(String path) throws Exception {
        byte[] b = Files.readAllBytes(Paths.get(path));
        String head = new String(b, 0, 40, "US-ASCII");
        String[] t = head.split("\\s+");
        int w = Integer.parseInt(t[1]), h = Integer.parseInt(t[2]);
        int off = b.length - w * h;
        int[][] img = new int[h][w];
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) img[y][x] = b[off + y * w + x] & 255;
        return img;
    }

    static double corr(int[][] ref, int[] dec, int decLines, int col0, int lineOff) {
        double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
        int n = 0;
        for (int y = 2; y < ref.length - 2; y++) {
            int dy = y + lineOff;
            if (dy < 0 || dy >= decLines) continue;
            for (int x = 0; x < ref[0].length; x++) {
                double a = ref[y][x];
                double b = dec[dy * AptDecoder.LINE + col0 + x] & 255;
                sa += a; sb += b; saa += a * a; sbb += b * b; sab += a * b; n++;
            }
        }
        double cov = sab / n - sa / n * sb / n;
        return cov / Math.sqrt((saa / n - sa / n * sa / n) * (sbb / n - sb / n * sb / n));
    }

    public static void main(String[] a) throws Exception {
        AptDecoder dec;
        if (a[0].endsWith(".wav")) {
            try (WavReader w = new WavReader(new FileInputStream(a[0]))) {
                dec = new AptDecoder(w.sampleRate);
                float[] buf = new float[4096];
                int n;
                while ((n = w.read(buf)) > 0) dec.process(buf, 0, n);
            }
        } else {
            byte[] raw = Files.readAllBytes(Paths.get(a[0]));
            FloatBuffer fb = ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN).asFloatBuffer();
            float[] s = new float[fb.remaining()];
            fb.get(s);
            dec = new AptDecoder(48000);
            for (int i = 0; i < s.length; i += 4096) dec.process(s, i, Math.min(4096, s.length - i));
        }
        int lines = dec.lineCount();
        int[] img = dec.render(false);
        int[][] refA = pgm(a[1]), refB = pgm(a[2]);
        // the decoder may start a line or two late: align vertically
        double bestA = -1, bestB = -1;
        int bestOff = 0;
        for (int off = -4; off <= 4; off++) {
            double ca = corr(refA, img, lines, AptDecoder.IMAGE_A, off);
            if (ca > bestA) { bestA = ca; bestOff = off; }
        }
        bestB = corr(refB, img, lines, AptDecoder.IMAGE_B, bestOff);
        if (a.length > 3) {
            try (FileOutputStream o = new FileOutputStream(a[3])) {
                o.write(("P5\n" + AptDecoder.LINE + " " + lines + "\n255\n").getBytes());
                for (int v : img) o.write(v & 255);
            }
        }
        boolean ok = lines >= refA.length - 4 && bestA > 0.95 && bestB > 0.95;
        System.out.printf("%d Zeilen (Soll %d), Korrelation Kanal A %.3f, Kanal B %.3f, Sync %.2f %s%n",
            lines, refA.length, bestA, bestB, dec.syncQuality(), ok ? "OK" : "FAIL");
        if (!ok) System.exit(1);
    }
}
