// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.fax;

import java.util.Arrays;

/**
 * One radiofax picture as it came in: the demodulated subcarrier frequency, FaxDecoder.WIDTH
 * samples per nominal line, kept unscaled so that the left edge (phase), the slant (clock error of
 * the receiver) and the tuning offset can still be changed after reception. Pure Java.
 */
public final class FaxPicture {
    /** Stored range: the centre frequency -RANGE_HZ .. +RANGE_HZ in 256 steps (black -400, white +400). */
    static final float RANGE_HZ = 640f;

    /** Index of cooperation: 576 (1810 pixels per line) or 288 (905 pixels per line). */
    public final int ioc;
    /** True when the picture was started by hand, without start tone or phasing. */
    public final boolean manual;
    private byte[] data = new byte[FaxDecoder.WIDTH * 64];
    private int count;
    private float offsetHz;

    FaxPicture(int ioc, boolean manual) {
        this.ioc = ioc;
        this.manual = manual;
    }

    void append(float hz) {
        if (count == data.length) data = Arrays.copyOf(data, Math.min(data.length * 2, FaxDecoder.WIDTH * (FaxDecoder.MAX_LINES + 1)));
        if (count == data.length) return;
        int v = Math.round((hz + RANGE_HZ) * (255f / (2 * RANGE_HZ)));
        data[count++] = (byte) (v < 0 ? 0 : Math.min(v, 255));
    }

    /** Drops the first n samples (what came before the first picture line). */
    void dropHead(int n) {
        n = Math.max(0, Math.min(n, count));
        System.arraycopy(data, n, data, 0, count - n);
        count -= n;
    }

    /** Drops the last n samples (stop tone, noise after the signal was lost). */
    void dropTail(int n) { count = Math.max(0, count - n); }

    void setOffset(float hz) { offsetHz = hz; }

    int samples() { return count; }

    /** Tuning error of the receiver in Hz as measured on the start tone or the phasing lines. */
    public float offsetHz() { return offsetHz; }

    /** Pixels per line of the rendered picture. */
    public int width() { return ioc == 288 ? FaxDecoder.WIDTH / 2 : FaxDecoder.WIDTH; }

    /** Complete lines available for the given left edge (0..WIDTH-1 samples) and slant (ppm). */
    public int lines(int phase, double slantPpm) {
        double line = FaxDecoder.WIDTH * (1 + slantPpm * 1e-6);
        return Math.max(0, (int) ((count - Math.floorMod(phase, FaxDecoder.WIDTH)) / line));
    }

    /**
     * Renders lines [firstLine, firstLine + n) as opaque grey ARGB pixels into out, row after row.
     * phase moves the left edge (in samples of a line of FaxDecoder.WIDTH), slantPpm is the clock
     * error to take out (positive: the lines of the uncorrected picture run to the right), div
     * shrinks the picture (2 = half width and height, averaged). Returns the width of a row;
     * the number of rows written is n / div.
     */
    public int render(int[] out, int firstLine, int n, int phase, double slantPpm, int div) {
        int hstep = div * (ioc == 288 ? 2 : 1);
        int w = FaxDecoder.WIDTH / hstep;
        double line = FaxDecoder.WIDTH * (1 + slantPpm * 1e-6);
        int ph = Math.floorMod(phase, FaxDecoder.WIDTH);
        // black = centre - 400 Hz, white = centre + 400 Hz, the centre moved by the tuning error
        int[] lut = new int[256];
        for (int v = 0; v < 256; v++) {
            float hz = v * (2 * RANGE_HZ / 255f) - RANGE_HZ - offsetHz;
            lut[v] = Math.max(0, Math.min(255, Math.round((hz + 400f) * (255f / 800f))));
        }
        int rows = n / div;
        int[] sum = new int[w];
        for (int r = 0; r < rows; r++) {
            Arrays.fill(sum, 0);
            for (int d = 0; d < div; d++) {
                int start = (int) Math.round((firstLine + r * div + d) * line) + ph;
                for (int x = 0; x < w * hstep; x++) {
                    int i = start + x;
                    if (i < count) sum[x / hstep] += lut[data[i] & 255];
                }
            }
            int per = div * hstep;
            for (int x = 0; x < w; x++) {
                int g = sum[x] / per;
                out[r * w + x] = 0xFF000000 | g << 16 | g << 8 | g;
            }
        }
        return w;
    }
}
