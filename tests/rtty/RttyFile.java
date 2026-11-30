// Replay tool: decodes a recording of RTTY audio (WAV, or 48 kHz float32) with the app's
// RttyDecoder and prints the text, with the tones and polarity it found. Recordings are not part
// of the repository.
// Usage: java RttyFile <in.wav|in.f32> [baud=45.45] [shift=170] [center=1000] [polarity=auto|normal|reverse] [usos=1]
import app.pocketspectra.apt.WavReader;
import app.pocketspectra.rtty.RttyDecoder;
import java.io.FileInputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.HashMap;
import java.util.Locale;
import java.util.Map;

public class RttyFile {
    public static void main(String[] a) throws Exception {
        Map<String, String> o = new HashMap<>();
        for (int i = 1; i < a.length; i++) {
            String[] kv = a[i].split("=", 2);
            o.put(kv[0], kv[1]);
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
        RttyDecoder d = new RttyDecoder(rate);
        d.configure(Double.parseDouble(o.getOrDefault("baud", "45.45")), Double.parseDouble(o.getOrDefault("shift", "170")));
        d.setCenter(Double.parseDouble(o.getOrDefault("center", String.valueOf(RttyDecoder.CENTER))));
        String pol = o.getOrDefault("polarity", "auto");
        d.setPolarity(pol.equals("normal") ? RttyDecoder.NORMAL : pol.equals("reverse") ? RttyDecoder.REVERSE : RttyDecoder.AUTO);
        d.setUnshiftOnSpace(!o.getOrDefault("usos", "1").equals("0"));
        System.err.printf(Locale.ROOT, "%s: %.1f s bei %.0f Hz%n", a[0], s.length / rate, rate);
        StringBuilder text = new StringBuilder();
        int block = (int) (rate / 10), chars = 0;
        double nextReport = 0;
        for (int i = 0; i < s.length; i += block) {
            d.process(s, i, Math.min(block, s.length - i));
            String t = d.takeText();
            text.append(t);
            chars += t.length();
            double sec = (i + block) / rate;
            if (sec >= nextReport) {
                nextReport += 5;
                System.err.printf(Locale.ROOT, "%6.1f s  Mark %s Hz, Space %s Hz, Ablage %+.0f Hz, %s, Qualität %.2f%s, %d Zeichen%n", sec,
                    hz(d.markHz()), hz(d.spaceHz()), d.offsetHz(), d.reversed() ? "umgekehrt" : "normal", d.quality(),
                    d.open() ? " (offen)" : "", chars);
            }
        }
        System.out.println(text);
    }

    static String hz(double v) {
        return Double.isNaN(v) ? "-" : String.format(Locale.ROOT, "%.0f", v);
    }
}
