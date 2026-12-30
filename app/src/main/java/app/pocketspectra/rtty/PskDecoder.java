// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.rtty;

/**
 * PSK31 decoder (BPSK31, also BPSK63 and BPSK125): differential phase shift keying with Varicode,
 * the keyboard mode of radio amateurs by Peter Martinez, G3PLX. A bit 0 is a phase reversal, a 1
 * none; characters are separated by 00 and never hold 00 themselves.
 *
 * Path: baseband of [AudioBaseband]; one pulse filter about 1.4 bits long, 32 samples per bit; bit
 * clock from the amplitude, which dips at every reversal (feed-forward estimate, smoothed); each bit
 * against the one before. The spectrum finds the signal up to [#searchHz()] off, then the phase of
 * the bits keeps the mixer on it. A squelch on how clearly the phases sit at 0 or 180 degrees keeps
 * noise from printing.
 *
 * Pure Java (no Android classes) so it can be tested on a PC.
 */
public final class PskDecoder extends AudioBaseband {
    private static final float SQUELCH_OPEN = 0.55f, SQUELCH_CLOSE = 0.3f;
    private static final float PENDING_MIN = 0.6f;       // mean phase quality of a character to be held back for later
    private static final float SNR_MIN = 2.5f;           // band power over the median of the spectrum
    private static final int PENDING_MAX = 16;           // characters held back while the squelch is shut
    private static final double PULSE_BITS = 1.4;        // length of the pulse filter

    private double baud;
    private int dec2, decCount2;
    private double sps;                                  // samples per bit after the second decimation
    private float[] pulse, hRe, hIm;
    private int hPos;
    // bit clock
    private double count, next, clkRe, clkIm, level;
    private double zRe, zIm;                             // filter output one sample ago
    private double bRe, bIm;                             // last bit
    private float quality;
    private double snr;
    private boolean open;
    // Varicode
    private int code, codeBits;
    private double codeQuality;
    private final StringBuilder pending = new StringBuilder();
    private float recent;                                // quality of the last bits
    private double bitLevel;                             // average power of the bits, about a second
    private boolean gone;                                // the power fell away at once: the transmitter went off
    private String last = "";                            // last character, printed only if the signal goes on
    private int lastBits;
    private float usual;                                 // slow average: what the signal's quality has been
    private boolean lastNewline;

    public PskDecoder(double rate) {
        super(rate);
        configure(31.25);
    }

    /** Baud rate (31.25, 62.5, 125); resets the decoder state. */
    public void configure(double baud) {
        this.baud = baud;
        dec2 = Math.max(1, (int) Math.round(fs / (32 * baud)));
        sps = fs / dec2 / baud;
        int len = (int) Math.round(PULSE_BITS * fs / baud);
        pulse = new float[len];
        double sum = 0;
        for (int i = 0; i < len; i++) sum += pulse[i] = (float) (0.5 - 0.5 * Math.cos(2 * Math.PI * (i + 0.5) / len));
        for (int i = 0; i < len; i++) pulse[i] /= (float) sum;
        hRe = new float[2 * len];
        hIm = new float[2 * len];
        hPos = 0;
        resetSearch();
        resetBits();
    }

    @Override
    public void setCenter(double hz) {
        super.setCenter(hz);
        if (pulse != null) resetBits();
    }

    private void resetBits() {
        count = 0;
        next = sps;
        clkRe = clkIm = level = 0;
        bRe = bIm = 0;
        quality = 0;
        open = false;
        code = 0;
        codeBits = 0;
        codeQuality = 0;
        pending.setLength(0);
        recent = 0;
        bitLevel = 0;
        gone = false;
        last = "";
        lastNewline = false;
    }

    /** How far off the signal is looked for, Hz either way. */
    public double searchHz() {
        return Math.max(30, baud * 0.8);
    }

    @Override
    void sample(double re, double im) {
        int len = pulse.length;
        hRe[hPos] = hRe[hPos + len] = (float) re;
        hIm[hPos] = hIm[hPos + len] = (float) im;
        if (++hPos == len) hPos = 0;
        if (++decCount2 < dec2) return;
        decCount2 = 0;
        double yr = 0, yi = 0;
        for (int k = 0; k < len; k++) {
            yr += pulse[k] * hRe[hPos + k];
            yi += pulse[k] * hIm[hPos + k];
        }
        // the power swings with the bits: its component at the bit rate gives the middle of a bit
        double p = yr * yr + yi * yi, a = 1 / (30 * sps), w = 2 * Math.PI * count / sps;
        clkRe += (p * Math.cos(w) - clkRe) * a;
        clkIm += (p * Math.sin(w) - clkIm) * a;
        level += (p - level) * a;
        count++;
        if (count >= next) {
            double f = count - next;  // 0..1 samples late
            bit(yr + (zRe - yr) * f, yi + (zIm - yi) * f);
            double err = 0;
            if (Math.hypot(clkRe, clkIm) > 0.05 * level) {
                double want = Math.atan2(clkIm, clkRe) / (2 * Math.PI) * sps + 1;  // count is one ahead of the sample
                err = (want - next) % sps;
                if (err > sps / 2) err -= sps;
                if (err < -sps / 2) err += sps;
            }
            next += sps + 0.15 * err;
        }
        zRe = yr;
        zIm = yi;
    }

    private void bit(double re, double im) {
        double dr = re * bRe + im * bIm, di = im * bRe - re * bIm;
        bRe = re;
        bIm = im;
        double m = dr * dr + di * di;
        if (m <= 0) return;
        // twice the angle: reversals and no reversals fall together
        float c = (float) ((dr * dr - di * di) / m);
        quality += (c - quality) * 0.03f;
        recent += (c - recent) * 0.12f;
        double p = re * re + im * im;
        if (usual > 0.8f && p < 0.03 * bitLevel) {
            gone = true;
            last = "";
        } else if (gone && recent > 0.9f * usual) gone = false;
        bitLevel += (p - bitLevel) * 0.03;
        usual = open ? usual + (c - usual) * 0.006f : quality;
        if (!last.isEmpty() && ++lastBits == 10) {
            if (recent > 0.7f * usual * usual * usual) print(last);  // else the signal just ended, that was noise
            last = "";
        }
        if (snr > SNR_MIN) {
            double hz = Math.atan2(2 * dr * di, dr * dr - di * di) / 2 / (2 * Math.PI) * baud;
            double range = searchHz() + baud / 4;
            afc = Math.max(-range, Math.min(range, afc + hz * (open ? 0.05 : 0.08)));
            setMixer();
        }
        if (open && quality < SQUELCH_CLOSE) open = false;
        else if (!open && quality > SQUELCH_OPEN && snr > SNR_MIN) {
            open = true;
            out.append(pending);
            pending.setLength(0);
        }

        codeQuality += c;
        codeBits++;
        code = code << 1 | (dr > 0 ? 1 : 0);
        if ((code & 3) != 0) {
            if (codeBits > 14) code = code & 0xFFFF | 0x10000;  // no character is that long: a carrier
            return;
        }
        int ch = character(code >> 2);
        float q = (float) (codeQuality / codeBits);
        code = 0;
        codeBits = 0;
        codeQuality = 0;
        if (ch < 0 || gone || !open && (q < PENDING_MIN || quality < SQUELCH_CLOSE)) return;
        if (!last.isEmpty()) print(last);
        last = "";
        if (ch == 13) ch = 10;
        boolean second = ch == 10 && lastNewline;  // CR LF: one new line
        lastNewline = ch == 10 && !second;
        if (second || ch != 10 && ch < 32 || ch >= 127 && ch < 160) return;
        last = String.valueOf((char) ch);
        lastBits = 0;
    }

    private void print(String s) {
        if (open) {
            out.append(s);
            return;
        }
        pending.append(s);
        if (pending.length() > PENDING_MAX) pending.delete(0, pending.length() - PENDING_MAX);
    }

    @Override
    void searched() {
        // the strongest stretch as wide as the signal within the search range, then its centre of gravity
        double binHz = fs / FFT, range = searchHz();
        int half = Math.max(2, (int) Math.round(0.75 * baud / binHz)), kr = (int) Math.ceil(range / binHz), bestK = 0;
        double best = -1;
        for (int k = -kr; k <= kr; k++) {
            double s = band(k * binHz, half);
            if (s > best) {
                best = s;
                bestK = k;
            }
        }
        double floor = median(range + Math.max(200, 4 * baud));
        snr = floor > 0 ? best / ((2 * half + 1) * floor) : 0;
        if (open || snr < SNR_MIN || spectra < 6) return;
        double s = 0, m = 0;
        for (int k = bestK - half; k <= bestK + half; k++) {
            double p = Math.max(0, powerAt(k) - floor);
            s += p;
            m += p * k;
        }
        if (s <= 0) return;
        double target = m / s * binHz;
        // near enough for the phase to pull in (a quarter of the baud rate): leave it to the phase
        if (Math.abs(target - afc) > baud / 5) {
            afc = target;
            setMixer();
        }
    }

    /** How clearly the phases sit at 0 or 180 degrees, 0..1. */
    public float quality() {
        return Math.max(0, quality);
    }

    /** Whether the squelch lets text through. */
    public boolean open() {
        return open;
    }

    /** Power in the signal's bandwidth over the noise around it (linear). */
    public double snr() {
        return snr;
    }

    /** Whether something is there that could be a signal. */
    public boolean found() {
        return snr > SNR_MIN;
    }

    // ------------------------------------------------------------------ Varicode

    /** Varicode of the characters 0 to 127 (ITU-R M.2034), the first bit sent leftmost. */
    static final String[] ASCII = ("1010101011 1011011011 1011101101 1101110111 1011101011 1101011111 1011101111 1011111101 "
        + "1011111111 11101111 11101 1101101111 1011011101 11111 1101110101 1110101011 "
        + "1011110111 1011110101 1110101101 1110101111 1101011011 1101101011 1101101101 1101010111 "
        + "1101111011 1101111101 1110110111 1101010101 1101011101 1110111011 1011111011 1101111111 "
        + "1 111111111 101011111 111110101 111011011 1011010101 1010111011 101111111 "
        + "11111011 11110111 101101111 111011111 1110101 110101 1010111 110101111 "
        + "10110111 10111101 11101101 11111111 101110111 101011011 101101011 110101101 "
        + "110101011 110110111 11110101 110111101 111101101 1010101 111010111 1010101111 "
        + "1010111101 1111101 11101011 10101101 10110101 1110111 11011011 11111101 "
        + "101010101 1111111 111111101 101111101 11010111 10111011 11011101 10101011 "
        + "11010101 111011101 10101111 1101111 1101101 101010111 110110101 101011101 "
        + "101110101 101111011 1010101101 111110111 111101111 111111011 1010111111 101101101 "
        + "1011011111 1011 1011111 101111 101101 11 111101 1011011 "
        + "101011 1101 111101011 10111111 11011 111011 1111 111 "
        + "111111 110111111 10101 10111 101 110111 1111011 1101011 "
        + "11011111 1011101 111010101 1010110111 110111011 1010110101 1011010111 1110110101").split(" ");

    /** Character by code; the codes for 128 to 255 (Latin-1) are those left over, in ascending order. */
    private static final short[] BY_CODE = table();

    private static short[] table() {
        short[] t = new short[1 << 12];
        java.util.Arrays.fill(t, (short) -1);
        for (int i = 0; i < 128; i++) t[Integer.parseInt(ASCII[i], 2)] = (short) i;
        int next = 128;
        for (int c = Integer.parseInt("1110111101", 2); c < t.length && next < 256; c++) {
            if ((c & 1) == 1 && t[c] < 0 && !Integer.toBinaryString(c).contains("00")) t[c] = (short) next++;
        }
        return t;
    }

    /** Character 0..255 for a code without its 00, or -1. */
    static int character(int code) {
        return code <= 0 || code >= BY_CODE.length ? -1 : BY_CODE[code];
    }
}
