// Host test: decodes 48 kHz float32 audio with the app's SSTV decoder (Robot36 via SstvBridge)
// and writes the first complete picture as PPM.  Usage: java SstvTest <in.f32> <out.ppm>
import java.io.BufferedOutputStream;
import java.io.FileOutputStream;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import java.nio.file.Files;
import java.nio.file.Paths;
import xdsopl.robot36.SstvBridge;

public class SstvTest {
    public static void main(String[] a) throws Exception {
        byte[] raw = Files.readAllBytes(Paths.get(a[0]));
        FloatBuffer fb = ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN).asFloatBuffer();
        SstvBridge d = new SstvBridge(48000);
        float[] block = new float[1024];
        String mode = "?";
        while (fb.remaining() >= block.length) {
            fb.get(block);
            if (d.process(block)) mode = d.modeName();
            if (d.complete()) {
                int w = d.width(), h = d.height();
                int[] p = d.pixels();
                try (OutputStream o = new BufferedOutputStream(new FileOutputStream(a[1]))) {
                    o.write(("P6\n" + w + " " + h + "\n255\n").getBytes());
                    for (int i = 0; i < w * h; i++) {
                        o.write((p[i] >> 16) & 255);
                        o.write((p[i] >> 8) & 255);
                        o.write(p[i] & 255);
                    }
                }
                System.out.println(mode + " " + w + "x" + h);
                return;
            }
        }
        System.out.println("NO PICTURE (mode " + mode + ", line " + d.line() + ")");
    }
}
