// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.rtty;

/**
 * RTTY (radioteletype) decoder: two-tone FSK, asynchronous 5-bit ITA2 characters with one start
 * bit and 1 to 2 stop bits, 45.45, 50 or 75 baud, shift 85 to 850 Hz.
 *
 * Input: the audio of an SSB receiver at any sample rate, the two tones centred on [#center()]
 * (CENTER Hz unless set). "Normal" polarity means mark (stop bit, idle) is the higher audio tone,
 * which in USB is the higher radio frequency, as amateurs send it; "reverse" the other way round.
 *
 * Path: tones and frequency search as in [FskTones]; start edge, then one decision at the end of
 * each bit. Two framers run at once, one per polarity; with automatic polarity the one with the
 * better frames is shown. A squelch on frame quality and tone SNR keeps noise from printing.
 *
 * Pure Java (no Android classes) so it can be tested on a PC.
 */
public final class RttyDecoder extends FskTones {
    public static final int AUTO = 0, NORMAL = 1, REVERSE = 2;

    private static final float SQUELCH_OPEN = 0.6f, SQUELCH_CLOSE = 0.45f;
    private static final int PENDING_MAX = 8;            // characters held back while the squelch is shut

    private int polarity = AUTO;
    private boolean unshiftOnSpace = true;
    private final Framer normal = new Framer(), reverse = new Framer();
    private Framer shown = normal;
    private boolean decided;  // automatic polarity: the shown framer has been clearly better since its squelch opened

    public RttyDecoder(double rate) {
        super(rate);
        configure(45.45, 170);
    }

    /** Baud rate (45.45, 50, 75) and shift in Hz (85, 170, 450, 850); resets the decoder state. */
    public void configure(double baud, double shift) {
        setupTones(baud, shift);
        normal.reset();
        reverse.reset();
        shown = polarity == REVERSE ? reverse : normal;
        decided = false;
    }

    /** AUTO, NORMAL (mark is the higher tone) or REVERSE. */
    public void setPolarity(int p) {
        polarity = p;
        if (p == NORMAL) shown = normal;
        if (p == REVERSE) shown = reverse;
    }

    /** "Unshift on space": a space in figures switches back to letters. */
    public void setUnshiftOnSpace(boolean on) {
        unshiftOnSpace = on;
    }

    @Override
    void value(float v, float prevV) {
        normal.step(v, prevV);
        reverse.step(-v, -prevV);
        if (polarity == AUTO) {
            Framer other = shown == normal ? reverse : normal;
            if (other.quality > shown.quality + 0.2f) {
                shown = other;
                decided = false;
            }
        }
    }

    /** Frame quality of the polarity shown, 0..1. */
    public float quality() {
        return shown.quality;
    }

    /** Whether the squelch lets text through. */
    public boolean open() {
        return shown.open;
    }

    /** Polarity in use: true when mark is the lower tone. */
    @Override
    public boolean reversed() {
        return shown == reverse;
    }

    // ------------------------------------------------------------------ framing and ITA2

    /** Start/stop framing for one polarity, with its own shift state and quality. */
    private final class Framer {
        int bit = -1;          // -1: waiting for a start edge, else the bit being sampled
        double edge;           // decimated sample time of the start edge
        final float[] v = new float[7];
        boolean figs, open;
        float quality;
        long lastFrame;
        final StringBuilder pending = new StringBuilder();

        void reset() {
            bit = -1;
            figs = false;
            open = false;
            quality = 0;
            pending.setLength(0);
        }

        void step(float cur, float prev) {
            if (bit < 0) {
                if (prev > 0 && cur <= 0) {  // mark -> space: the filter output crosses half way into the start bit
                    edge = pos - 1 + prev / (prev - cur);
                    bit = 0;
                }
                return;
            }
            // each bit is decided where the moving sum covers it exactly: half a bit after its middle
            if (pos < Math.round(edge + (bit + 0.5) * n)) return;
            v[bit] = cur;
            if (bit == 0 && cur > -0.2f) {  // no start bit after all
                bit = -1;
                return;
            }
            if (++bit < 7) return;
            bit = -1;
            boolean ok = v[0] < 0 && v[6] > 0;
            float q = 0;
            if (ok) {
                for (float b : v) q += Math.min(1f, Math.abs(b));
                q /= 7;
            }
            quality += (q - quality) * 0.2f;
            if (open && quality < SQUELCH_CLOSE) {
                open = false;
                if (this == shown) decided = false;
            }
            else if (!open && quality > SQUELCH_OPEN && toneSnr > toneSnrMin) open = true;
            // held back while the squelch is shut: only a run of good frames without a pause
            if (!ok || q <= 0.6f || pos - lastFrame > 12 * n) pending.setLength(0);
            lastFrame = pos;
            if (!ok) return;
            int code = 0;
            for (int k = 1; k <= 5; k++) if (v[k] > 0) code |= 1 << (k - 1);
            String c = character(code);
            if (c == null || q <= 0.6f) return;
            // with automatic polarity, only while this one is clearly the better of the two
            Framer other = this == normal ? reverse : normal;
            if (open && this == shown && (polarity != AUTO || decided || (decided = quality > other.quality + 0.15f))) {
                out.append(pending);
                out.append(c);
                pending.setLength(0);
            } else {
                pending.append(c);
                if (pending.length() > PENDING_MAX) pending.delete(0, pending.length() - PENDING_MAX);
            }
        }

        /** ITA2 character for a code (element 1 in bit 0); updates the shift; null for none. */
        String character(int code) {
            switch (code) {
                case 0x1F: figs = false; return null;
                case 0x1B: figs = true; return null;
                case 0x04:
                    if (unshiftOnSpace) figs = false;
                    return " ";
                case 0x02: return "\n";
                case 0x08: return null;  // CR: the line feed makes the new line
                case 0x00: return null;
                default: break;
            }
            char ch = (figs ? FIGS : LTRS).charAt(code);
            return ch == '_' ? null : String.valueOf(ch);
        }
    }

    /**
     * ITA2 (CCITT, ITU-T S.1) by code, element 1 in bit 0. Figures as in ITA2, not the US TTY variant
     * (which has $ ! & # ' " ; where ITA2 has who-are-you, the three national positions F G H, bell,
     * + and =). F G H are national; the ITA2 table gives ! & £. '_' = nothing printed (controls, bell, WRU).
     */
    static final String LTRS = "_E_A_SIU_DRJNFCKTZLWHYPQOBG_MXV_";
    static final String FIGS = "_3_-_'87__4_,!:(5+)2£6019?&_./=_";
}
