// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.rtty;

/**
 * NAVTEX decoder: SITOR-B (ITU-R M.625, collective B-mode), two-tone FSK, 100 baud, shift 170 Hz.
 * Every character has 7 bits, exactly four of them B (the higher radio frequency), and is sent
 * twice: first in a DX slot, again in the RX slot five characters later.
 *
 * Path: tones as in [FskTones]; bit clock from the soft values; character and slot position from how
 * often a valid character comes again five characters later (or the phasing signals alternate) in
 * each of the 14 possible positions and both polarities. The two copies are added as soft values;
 * the four highest are the character, so it can come out right though both copies are damaged. Where
 * the fourth and the fifth lie too close together, '*' stands for an unreadable character.
 *
 * Pure Java (no Android classes) so it can be tested on a PC.
 */
public final class NavtexDecoder extends FskTones {
    public static final double BAUD = 100, SHIFT = 170;
    /** Stands for a character that could not be read. */
    public static final char ERROR = '*';

    private static final float LOCK = 0.4f, UNLOCK = 0.1f, SWITCH = 0.3f;
    private static final float MARGIN_MIN = 0.12f;       // 4th over 5th bit, sum of two copies (-2..2)
    private static final int ALPHA = 0x0F, BETA = 0x33, RQ = 0x66, CR = 0x78, LF = 0x6C, SPACE = 0x5C, LTRS = 0x5A, FIGS = 0x36;

    /** Letters by code (ITU-R M.625 table 1, first bit in bit 0, B = 1); the figures are those of ITA2. */
    private static final String CODES =
        "17J1BF1DC1EK27W2BY2DP2EQ35G39M3AX3CV47A4BS4DI4EU53D55R56E59N63Z65L69H71O72B74T";
    private static final char[] LETTER = new char[128];

    static {
        for (int i = 0; i < CODES.length(); i += 3) LETTER[Integer.parseInt(CODES.substring(i, i + 2), 16)] = CODES.charAt(i + 2);
    }

    // bit clock
    private double next, clkRe, clkIm;
    // bits: soft values and the code ending with each
    private final float[] soft = new float[64];
    private final int[] codes = new int[64];
    private long bits;
    // position: evidence per polarity and bit count modulo 14 that an RX slot ends there
    private final float[][] evidence = new float[2][14];
    private boolean locked, inverted;
    private int slot, misses;
    // text
    private boolean figs;
    private final StringBuilder held = new StringBuilder();

    public NavtexDecoder(double rate) {
        super(rate);
        toneSnrMin = 2f;  // the repetition tells signal and noise apart better than the level (noise: 1.3)
        reset();
    }

    /** Forgets the signal. */
    public void reset() {
        setupTones(BAUD, SHIFT);
        next = n;
        clkRe = clkIm = 0;
        bits = 0;
        java.util.Arrays.fill(soft, 0);
        java.util.Arrays.fill(codes, 0);
        for (float[] e : evidence) java.util.Arrays.fill(e, 0);
        locked = inverted = figs = false;
        misses = 0;
        held.setLength(0);
    }

    @Override
    void value(float v, float prev) {
        // at the end of a bit the moving sum covers it exactly and |v| is highest
        double a = 1.0 / (40 * n), w = 2 * Math.PI * (pos % n) / n, e = v * v;
        clkRe += (e * Math.cos(w) - clkRe) * a;
        clkIm += (e * Math.sin(w) - clkIm) * a;
        if (pos < next) return;
        double err = (Math.atan2(clkIm, clkRe) / (2 * Math.PI) * n - next) % n;
        if (err > n / 2.0) err -= n;
        if (err < -n / 2.0) err += n;
        // following a clock that is off takes a whole sample now and then; far off it jumps closer
        next = Math.max(next + n + 0.15 * err, pos + 1);
        bit(v);
    }

    private void bit(float v) {
        bits++;
        soft[(int) (bits & 63)] = v;
        int code = 0;
        for (int k = 0; k < 7; k++) if (soft[(int) ((bits - 6 + k) & 63)] > 0) code |= 1 << k;
        codes[(int) (bits & 63)] = code;
        int at = (int) (bits % 14);
        for (int p = 0; p < 2; p++) {
            int flip = p == 0 ? 0 : 127;
            int c = code ^ flip, dx = codes[(int) ((bits - 35) & 63)] ^ flip, before = codes[(int) ((bits - 7) & 63)] ^ flip;
            boolean hit = c == ALPHA && before == RQ || c == dx && Integer.bitCount(c) == 4;
            evidence[p][at] += ((hit ? 1f : 0f) - evidence[p][at]) * 0.125f;
            if (locked && p == (inverted ? 1 : 0) && at == slot) misses = hit ? 0 : misses + 1;
        }
        lock();
        if (locked && at == slot) character();
    }

    private void lock() {
        int bp = 0, bs = 0;
        for (int p = 0; p < 2; p++) for (int s = 0; s < 14; s++) if (evidence[p][s] > evidence[bp][bs]) {
            bp = p;
            bs = s;
        }
        float cur = locked ? evidence[inverted ? 1 : 0][slot] : 0;
        if (evidence[bp][bs] > (locked ? cur + SWITCH : LOCK) && toneSnr() > toneSnrMin) {
            locked = true;
            inverted = bp == 1;
            slot = bs;
            misses = 0;
            figs = false;
            held.setLength(0);
        } else if (locked && cur < UNLOCK) {
            locked = false;
            held.setLength(0);  // what came after the signal went away
        }
    }

    /** The character whose second copy just ended, from both copies. */
    private void character() {
        if (misses == 0) {
            out.append(held);
            held.setLength(0);
        }
        float[] v = new float[7];
        float sign = inverted ? -1 : 1, phasing = 0;
        for (int k = 0; k < 7; k++) {
            float rx = sign * soft[(int) ((bits - 6 + k) & 63)], dx = sign * soft[(int) ((bits - 41 + k) & 63)];
            v[k] = rx + dx;
            phasing += ((ALPHA >> k & 1) == 1 ? rx : -rx) + ((RQ >> k & 1) == 1 ? dx : -dx);
        }
        float[] sorted = v.clone();
        java.util.Arrays.sort(sorted);
        // between messages RQ and alpha take turns: not two copies of one character
        if (phasing >= sorted[3] + sorted[4] + sorted[5] + sorted[6] - sorted[0] - sorted[1] - sorted[2]) {
            figs = false;
            return;
        }
        int code = 0;
        for (int k = 0; k < 7; k++) if (v[k] >= sorted[3]) code |= 1 << k;
        if (sorted[3] - sorted[2] < MARGIN_MIN) {
            print(ERROR);
            return;
        }
        switch (code) {
            case ALPHA: case BETA: case RQ: break;
            case LTRS: figs = false; break;
            case FIGS: figs = true; break;
            case SPACE: print(' '); break;
            case LF: print('\n'); break;
            case CR: break;  // the line feed makes the new line
            default:
                char c = LETTER[code];
                if (c != 0 && figs) c = RttyDecoder.FIGS.charAt(RttyDecoder.LTRS.indexOf(c));
                if (c != 0 && c != '_') print(c);
        }
    }

    /** Held back until the next two copies that match: after the end of the signal none do. */
    private void print(char c) {
        held.append(c);
        if (misses == 0) {
            out.append(held);
            held.setLength(0);
        }
    }

    /** How often the second copy of a character is the same as the first, 0..1. */
    public float quality() {
        return locked ? evidence[inverted ? 1 : 0][slot] : 0;
    }

    /** Whether the position of the characters is found. */
    public boolean open() {
        return locked;
    }

    /** Whether the tones are the other way round (receiver in LSB). */
    @Override
    public boolean reversed() {
        return inverted;
    }
}
