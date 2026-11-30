// Host test: decodes 48 kHz float32 audio from the radio path with the app's FaxDecoder and
// compares the picture with the transmitted chart (mean absolute error of the grey values 0..255
// and correlation coefficient, after aligning a few pixels and lines).
// Usage: java FaxTest <in.f32> <ref.pgm> <out.pgm> [key=value ...]
//   now=1         start by hand at the first sample (no start tone, no phasing)
//   edge=search   look for the left edge as a user does with the slider (else: as the decoder set it)
//   slant=<ppm>   slant correction used for the picture
//   skip=<n>      the first decoded line is line n of the chart
//   mae=<max> corr=<min>   limits (default 12 and 0.90)
//   offset=<Hz>   the tuning error the decoder must have measured (+-15 Hz)
//   expect=none   no picture may come out; prints when a start tone was heard and given up
import app.pocketspectra.fax.FaxDecoder;
import app.pocketspectra.fax.FaxPicture;
import java.io.BufferedOutputStream;
import java.io.FileOutputStream;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.HashMap;
import java.util.Locale;
import java.util.Map;

public class FaxTest {
    static final int W = FaxDecoder.WIDTH;

    static int[][] pgm(String path) throws Exception {
        byte[] b = Files.readAllBytes(Paths.get(path));
        String[] t = new String(b, 0, 40, "US-ASCII").split("\\s+");
        int w = Integer.parseInt(t[1]), h = Integer.parseInt(t[2]), off = b.length - w * h;
        int[][] img = new int[h][w];
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) img[y][x] = b[off + y * w + x] & 255;
        return img;
    }

    /** Mean absolute error and correlation of decoded lines against chart lines shifted by (dx, dy). */
    static double[] compare(int[][] ref, int[][] dec, int dx, int dy) {
        double err = 0, sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
        long n = 0;
        for (int y = 2; y < dec.length - 2; y++) {
            int ry = y + dy;
            if (ry < 0 || ry >= ref.length) continue;
            for (int x = 8; x < W - 8; x++) {
                double a = ref[ry][x], b = dec[y][x + dx];
                err += Math.abs(a - b);
                sa += a; sb += b; saa += a * a; sbb += b * b; sab += a * b; n++;
            }
        }
        if (n == 0) return new double[] {255, 0, 0};
        double cov = sab / n - sa / n * sb / n, var = (saa / n - sa / n * sa / n) * (sbb / n - sb / n * sb / n);
        return new double[] {err / n, var > 0 ? cov / Math.sqrt(var) : 0, n / (double) (W - 16)};
    }

    static int[][] render(FaxPicture p, int phase, double slant) {
        int lines = p.lines(phase, slant);
        int[][] img = new int[lines][W];
        int[] row = new int[W];
        for (int y = 0; y < lines; y++) {
            int w = p.render(row, y, 1, phase, slant, 1);
            for (int x = 0; x < W; x++) img[y][x] = row[x * w / W] & 255;  // IOC 288: 905 pixels, shown twice as wide
        }
        return img;
    }

    public static void main(String[] a) throws Exception {
        Map<String, String> opt = new HashMap<>();
        for (int i = 3; i < a.length; i++) opt.put(a[i].split("=")[0], a[i].split("=")[1]);
        boolean none = "none".equals(opt.get("expect"));
        double slant = Double.parseDouble(opt.getOrDefault("slant", "0"));
        int skip = Integer.parseInt(opt.getOrDefault("skip", "0"));
        double maxMae = Double.parseDouble(opt.getOrDefault("mae", "12")), minCorr = Double.parseDouble(opt.getOrDefault("corr", "0.90"));

        FloatBuffer fb = ByteBuffer.wrap(Files.readAllBytes(Paths.get(a[0]))).order(ByteOrder.LITTLE_ENDIAN).asFloatBuffer();
        float[] s = new float[fb.remaining()];
        fb.get(s);
        FaxDecoder d = new FaxDecoder(48000);
        if (opt.containsKey("now")) d.startNow();
        FaxPicture pic = null;
        int state = d.state(), pictures = 0;
        double toneAt = -1, gaveUpAt = -1;
        for (int i = 0; i < s.length; i += 1024) {
            d.process(s, i, Math.min(1024, s.length - i));
            if (d.state() != state) {
                if (d.state() == FaxDecoder.PHASING && toneAt < 0) toneAt = i / 48000.0;
                if (state == FaxDecoder.PHASING && d.state() == FaxDecoder.IDLE) gaveUpAt = i / 48000.0;
                state = d.state();
            }
            FaxPicture p = d.takeFinished();
            if (p != null) {
                pictures++;
                if (pic == null) pic = p;
            }
        }
        d.stopNow();  // the recording ends: as the user would, keep what has come in
        FaxPicture last = d.takeFinished();
        if (last != null) {
            pictures++;
            if (pic == null) pic = last;
        }
        if (none) {
            boolean ok = pictures == 0 && d.state() == FaxDecoder.IDLE;
            String tone = toneAt < 0 ? "kein Startton erkannt" : String.format(Locale.US, "Startton erkannt nach %.1f s, aufgegeben nach %.1f s", toneAt, gaveUpAt);
            System.out.println((pictures == 0 ? "kein Bild" : pictures + " Bild(er)") + ", " + tone + (ok ? " OK" : " FAIL"));
            System.exit(ok ? 0 : 1);
        }
        if (pic == null) {
            System.out.println("FAIL kein Bild (Zustand " + d.state() + ")");
            System.exit(1);
        }
        int[][] ref = pgm(a[1]);
        int phase = 0;
        if ("search".equals(opt.get("edge"))) {  // the edge that fits six lines of the chart best
            long best = Long.MAX_VALUE;
            int[][] dec = render(pic, 0, slant);
            for (int ph = 0; ph < W; ph++) {
                long err = 0;
                for (int k = 1; k <= 6; k++) {
                    int y = dec.length * k / 8;
                    for (int x = 0; x < W; x += 3) {
                        int i = x + ph;
                        err += Math.abs(ref[Math.min(ref.length - 1, y + skip)][x] - dec[y + (i >= W ? 1 : 0)][i % W]);
                    }
                }
                if (err < best) { best = err; phase = ph; }
            }
        }
        int[][] dec = render(pic, phase, slant);
        double[] best = {255, 0, 0};
        int bx = 0, by = 0;
        for (int dy = skip - 4; dy <= skip + 4; dy++)
            for (int dx = -6; dx <= 6; dx++) {
                double[] c = compare(ref, dec, dx, dy);
                if (c[0] < best[0]) { best = c; bx = dx; by = dy; }
            }
        try (OutputStream o = new BufferedOutputStream(new FileOutputStream(a[2]))) {
            o.write(("P5\n" + W + " " + dec.length + "\n255\n").getBytes());
            for (int[] row : dec) for (int v : row) o.write(v);
        }
        int want = ref.length - skip;
        boolean ok = pictures == 1 && best[2] >= want - 8 && dec.length <= want + 4 && best[0] <= maxMae && best[1] >= minCorr;
        String offset = "";
        if (opt.containsKey("offset")) {
            ok &= Math.abs(pic.offsetHz() - Double.parseDouble(opt.get("offset"))) <= 15;
            offset = String.format(Locale.US, ", Ablage %+.0f Hz", pic.offsetHz());
        }
        System.out.printf(Locale.US, "%d Zeilen (Soll %d)%s%s, Rand %d, Versatz %+d px %+d Zeilen, Fehler %.1f, Korrelation %.3f %s%n",
            dec.length, want, pic.manual ? ", von Hand" : "", offset, phase, bx, by - skip, best[0], best[1], ok ? "OK" : "FAIL");
        System.exit(ok ? 0 : 1);
    }
}
