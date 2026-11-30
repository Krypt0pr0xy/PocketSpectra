// Host test: decodes 48 kHz float32 audio from the radio path with the app's RttyDecoder and
// compares the text with what was sent (character error rate: edit distance / sent characters).
// Usage: java RttyTest <in.f32> <ref.txt> [key=value ...]
//   baud=45.45 shift=170     decoder settings
//   polarity=auto|normal|reverse  usos=0|1
//   cer=<max>        highest character error rate allowed (default 0: exact)
//   offset=<Hz>      tuning error the frequency search must have found (+-8 Hz)
//   reversed=1       the automatic polarity must have chosen "reverse"
//   expect=none      noise or carrier: at most maxchars=<n> characters (default 0) may come out
//   table=1          print the error rate only (for the noise sweep)
import app.pocketspectra.rtty.RttyDecoder;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.HashMap;
import java.util.Locale;
import java.util.Map;

public class RttyTest {
    static int distance(String a, String b) {
        int[] prev = new int[b.length() + 1], cur = new int[b.length() + 1];
        for (int j = 0; j <= b.length(); j++) prev[j] = j;
        for (int i = 1; i <= a.length(); i++) {
            cur[0] = i;
            for (int j = 1; j <= b.length(); j++) {
                int c = a.charAt(i - 1) == b.charAt(j - 1) ? 0 : 1;
                cur[j] = Math.min(Math.min(cur[j - 1] + 1, prev[j] + 1), prev[j - 1] + c);
            }
            int[] t = prev; prev = cur; cur = t;
        }
        return prev[b.length()];
    }

    public static void main(String[] args) throws Exception {
        Map<String, String> o = new HashMap<>();
        for (int i = 2; i < args.length; i++) {
            String[] kv = args[i].split("=", 2);
            o.put(kv[0], kv[1]);
        }
        FloatBuffer fb = ByteBuffer.wrap(Files.readAllBytes(Paths.get(args[0]))).order(ByteOrder.LITTLE_ENDIAN).asFloatBuffer();
        float[] audio = new float[fb.remaining()];
        fb.get(audio);
        String ref = new String(Files.readAllBytes(Paths.get(args[1])), StandardCharsets.UTF_8);

        RttyDecoder d = new RttyDecoder(48000);
        d.configure(Double.parseDouble(o.getOrDefault("baud", "45.45")), Double.parseDouble(o.getOrDefault("shift", "170")));
        String pol = o.getOrDefault("polarity", "auto");
        d.setPolarity(pol.equals("normal") ? RttyDecoder.NORMAL : pol.equals("reverse") ? RttyDecoder.REVERSE : RttyDecoder.AUTO);
        d.setUnshiftOnSpace(!o.getOrDefault("usos", "1").equals("0"));
        StringBuilder text = new StringBuilder();
        double offset = 0;
        for (int i = 0; i < audio.length; i += 4096) {
            d.process(audio, i, Math.min(4096, audio.length - i));
            text.append(d.takeText());
            if (!Double.isNaN(d.markHz())) offset = d.offsetHz();
        }
        String got = text.toString();
        boolean ok = true;
        String what;
        if (o.getOrDefault("expect", "").equals("none")) {
            int max = Integer.parseInt(o.getOrDefault("maxchars", "0"));
            ok = got.length() <= max;
            what = String.format(Locale.ROOT, "%d Zeichen in %.0f s (höchstens %d)", got.length(), audio.length / 48000.0, max);
            if (!got.isEmpty()) what += " \"" + got.replace("\n", "\\n") + "\"";
        } else {
            double cer = distance(got, ref) / (double) ref.length();
            if (o.containsKey("table")) {
                System.out.printf(Locale.ROOT, "%.4f%n", cer);
                return;
            }
            ok = cer <= Double.parseDouble(o.getOrDefault("cer", "0"));
            what = String.format(Locale.ROOT, "CER %.2f %% (%d Zeichen), Ablage %+.0f Hz, %s", 100 * cer, ref.length(), offset,
                d.reversed() ? "umgekehrt" : "normal");
            if (o.containsKey("offset")) {
                double want = Double.parseDouble(o.get("offset"));
                if (Math.abs(offset - want) > 8) {
                    ok = false;
                    what += String.format(Locale.ROOT, " (erwartet %+.0f Hz)", want);
                }
            }
            if (o.containsKey("reversed") && d.reversed() != o.get("reversed").equals("1")) {
                ok = false;
                what += " (falsche Polarität)";
            }
            if (!ok) what += "\n--- empfangen:\n" + got + "\n--- gesendet:\n" + ref;
        }
        System.out.println((ok ? "OK   " : "FAIL ") + what);
        System.exit(ok ? 0 : 1);
    }
}
