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
 * Path: mix the centre to 0 Hz, lowpass, decimate to about 6 kHz; one matched filter (moving sum
 * over one bit) per tone; automatic threshold correction (each tone's magnitude is scaled between
 * its own noise floor and peak, so a faded tone still decides); start edge, then one decision at
 * the end of each bit. Two framers run at once, one per polarity; with automatic polarity the one
 * with the better frames is shown. A smoothed spectrum (also the tuning display) finds the two
 * tones up to [#searchHz()] off and pulls the mixer onto them. A squelch on frame quality and tone
 * SNR keeps noise from printing.
 *
 * Pure Java (no Android classes) so it can be tested on a PC.
 */
public final class RttyDecoder {
    /** Default audio frequency between mark and space. */
    public static final double CENTER = 1000;
    public static final int AUTO = 0, NORMAL = 1, REVERSE = 2;
    /** Tuning display: SPEC_BINS values from CENTER - SPEC_SPAN/2 to CENTER + SPEC_SPAN/2. */
    public static final int SPEC_BINS = 120;
    public static final double SPEC_SPAN = 1800;

    private static final int FFT = 1024;                 // about 5.9 Hz per bin at 6 kHz
    private static final float SQUELCH_OPEN = 0.6f, SQUELCH_CLOSE = 0.45f;
    private static final float TONE_SNR_MIN = 4f;        // tone power over the median of the spectrum
    private static final int PENDING_MAX = 8;            // characters held back while the squelch is shut

    private final double rate;
    private final int dec;
    private final double fs;
    private double center = CENTER;
    private double baud = 45.45, shift = 170;
    private int polarity = AUTO;
    private boolean unshiftOnSpace = true;

    // mixer and decimating lowpass
    private double mixRe = 1, mixIm = 0, mixStepRe, mixStepIm;
    private final float[] lp;
    private final float[] hRe, hIm;
    private int hPos, decCount, renorm;
    // tone filters (moving sums over one bit)
    private int n;
    private double[] mRe, mIm, sRe, sIm;
    private double mSumRe, mSumIm, sSumRe, sSumIm;
    private int ring;
    private double tmRe = 1, tmIm = 0, tStepRe, tStepIm;
    // threshold correction
    private double mEnv, mNoise, sEnv, sNoise, attack, decay, floorRate;
    // frequency search: spectrum of the baseband derotated by the mixer correction
    private double afc;  // Hz, mixer runs at center + afc
    private double deRe = 1, deIm = 0, deStepRe = 1, deStepIm = 0;
    private final double[] fftRe = new double[FFT], fftIm = new double[FFT], win = new double[FFT];
    private final double[] bbRe = new double[FFT], bbIm = new double[FFT];
    private final double[] power = new double[FFT];
    private int bbPos, bbCount, spectra;
    private double toneSnr, markHz = Double.NaN, spaceHz = Double.NaN;

    private long pos;  // sample count after decimation
    private float prevV;
    private final Framer normal = new Framer(), reverse = new Framer();
    private Framer shown = normal;
    private boolean decided;  // automatic polarity: the shown framer has been clearly better since its squelch opened
    private final StringBuilder out = new StringBuilder();

    public RttyDecoder(double rate) {
        this.rate = rate;
        dec = Math.max(1, (int) Math.floor(rate / 6000));
        fs = rate / dec;
        // lowpass at 1100 Hz before decimation (Blackman windowed sinc)
        int taps = (int) Math.round(rate / 500) | 1;
        lp = new float[taps];
        double fc = 1100 / rate, sum = 0;
        for (int i = 0; i < taps; i++) {
            int k = i - taps / 2;
            double w = 0.42 - 0.5 * Math.cos(2 * Math.PI * i / (taps - 1)) + 0.08 * Math.cos(4 * Math.PI * i / (taps - 1));
            double h = k == 0 ? 2 * fc : Math.sin(2 * Math.PI * fc * k) / (Math.PI * k);
            lp[i] = (float) (h * w);
            sum += h * w;
        }
        for (int i = 0; i < taps; i++) lp[i] /= (float) sum;
        hRe = new float[taps * 2];
        hIm = new float[taps * 2];
        for (int i = 0; i < FFT; i++) win[i] = 0.5 - 0.5 * Math.cos(2 * Math.PI * i / FFT);
        setup();
    }

    /** Baud rate (45.45, 50, 75) and shift in Hz (85, 170, 450, 850); resets the decoder state. */
    public void configure(double baud, double shift) {
        this.baud = baud;
        this.shift = shift;
        setup();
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

    /** Audio frequency between the tones (default CENTER); resets the frequency search. */
    public void setCenter(double hz) {
        center = hz;
        afc = 0;
        setMixer();
    }

    public double center() {
        return center;
    }

    /** How far off the tones are looked for, Hz either way (less than half the shift for narrow shifts). */
    public double searchHz() {
        return Math.min(100, Math.max(30, shift * 0.6));
    }

    private void setup() {
        n = (int) Math.round(fs / baud);
        mRe = new double[n];
        mIm = new double[n];
        sRe = new double[n];
        sIm = new double[n];
        mSumRe = mSumIm = sSumRe = sSumIm = 0;
        ring = 0;
        double w = 2 * Math.PI * shift / 2 / fs;
        tStepRe = Math.cos(w);
        tStepIm = Math.sin(w);
        attack = 4.0 / n;
        decay = 1.0 / (16 * n);
        floorRate = 1.0 / (2 * n);
        mEnv = sEnv = mNoise = sNoise = 0;
        java.util.Arrays.fill(power, 0);
        spectra = 0;
        toneSnr = 0;
        markHz = spaceHz = Double.NaN;
        afc = 0;
        setMixer();
        normal.reset();
        reverse.reset();
        shown = polarity == REVERSE ? reverse : normal;
        decided = false;
    }

    private void setMixer() {
        double w = -2 * Math.PI * (center + afc) / rate;
        mixStepRe = Math.cos(w);
        mixStepIm = Math.sin(w);
        deStepRe = Math.cos(2 * Math.PI * afc / fs);
        deStepIm = Math.sin(2 * Math.PI * afc / fs);
    }

    public void process(float[] x, int off, int len) {
        final int taps = lp.length;
        for (int i = off; i < off + len; i++) {
            float a = x[i];
            float re = (float) (a * mixRe), im = (float) (a * mixIm);
            double r = mixRe * mixStepRe - mixIm * mixStepIm;
            mixIm = mixRe * mixStepIm + mixIm * mixStepRe;
            mixRe = r;
            if (++renorm == 4096) {
                renorm = 0;
                double g = 1 / Math.hypot(mixRe, mixIm);
                mixRe *= g;
                mixIm *= g;
            }
            // history twice over so the filter reads one contiguous run
            hRe[hPos] = hRe[hPos + taps] = re;
            hIm[hPos] = hIm[hPos + taps] = im;
            if (++hPos == taps) hPos = 0;
            if (++decCount < dec) continue;
            decCount = 0;
            double yr = 0, yi = 0;
            for (int k = 0; k < taps; k++) {
                yr += lp[k] * hRe[hPos + k];
                yi += lp[k] * hIm[hPos + k];
            }
            sample(yr, yi);
        }
    }

    /** One baseband sample at fs. */
    private void sample(double re, double im) {
        pos++;
        // spectrum input: undo the mixer correction so the spectrum stays put while afc moves
        double dr = deRe * deStepRe - deIm * deStepIm;
        deIm = deRe * deStepIm + deIm * deStepRe;
        deRe = dr;
        if ((pos & 1023) == 0) {
            double g = 1 / Math.hypot(deRe, deIm);
            deRe *= g;
            deIm *= g;
        }
        bbRe[bbPos] = re * deRe - im * deIm;
        bbIm[bbPos] = re * deIm + im * deRe;
        bbPos = (bbPos + 1) & (FFT - 1);
        if (++bbCount == FFT / 2) {
            bbCount = 0;
            spectrum();
        }

        // mark at +shift/2, space at -shift/2 (the "normal" view; reverse uses -v)
        double ur = re * tmRe + im * tmIm, ui = im * tmRe - re * tmIm;   // * e^-jwt
        double lr = re * tmRe - im * tmIm, li = im * tmRe + re * tmIm;   // * e^+jwt
        double r = tmRe * tStepRe - tmIm * tStepIm;
        tmIm = tmRe * tStepIm + tmIm * tStepRe;
        tmRe = r;
        if ((pos & 1023) == 0) {
            double g = 1 / Math.hypot(tmRe, tmIm);
            tmRe *= g;
            tmIm *= g;
        }
        mSumRe += ur - mRe[ring];
        mSumIm += ui - mIm[ring];
        sSumRe += lr - sRe[ring];
        sSumIm += li - sIm[ring];
        mRe[ring] = ur;
        mIm[ring] = ui;
        sRe[ring] = lr;
        sIm[ring] = li;
        if (++ring == n) ring = 0;
        double m = Math.hypot(mSumRe, mSumIm) / n, s = Math.hypot(sSumRe, sSumIm) / n;

        // peaks: fast up, slowly down; floors: what a filter gives while the other tone is on
        mEnv += (m - mEnv) * (m > mEnv ? attack : decay);
        sEnv += (s - sEnv) * (s > sEnv ? attack : decay);
        if (prevV < -0.5f) mNoise += (m - mNoise) * floorRate;
        if (prevV > 0.5f) sNoise += (s - sNoise) * floorRate;
        // automatic threshold correction (after Kok Chen's ATC): each tone above its own floor, clipped at its
        // peak; the threshold moves half way to the weaker tone, so a faded tone does not pull it off
        double em = Math.max(mEnv - mNoise, 0), es = Math.max(sEnv - sNoise, 0);
        double mm = Math.max(0, Math.min(m - mNoise, em)), ss = Math.max(0, Math.min(s - sNoise, es));
        double scale = 0.5 * (em + es);
        float v = scale > 1e-12 ? (float) ((mm - ss - 0.5 * (em - es)) / scale) : 0f;

        normal.step(v, prevV);
        reverse.step(-v, -prevV);
        prevV = v;
        if (polarity == AUTO) {
            Framer other = shown == normal ? reverse : normal;
            if (other.quality > shown.quality + 0.2f) {
                shown = other;
                decided = false;
            }
        }
    }

    // ------------------------------------------------------------------ spectrum and frequency search

    private void spectrum() {
        for (int i = 0; i < FFT; i++) {
            int k = (bbPos + i) & (FFT - 1);
            fftRe[i] = bbRe[k] * win[i];
            fftIm[i] = bbIm[k] * win[i];
        }
        fft(fftRe, fftIm);
        double a = spectra < 8 ? 1.0 / (spectra + 1) : 0.12;  // about 1.5 s
        spectra++;
        for (int i = 0; i < FFT; i++) power[i] += (fftRe[i] * fftRe[i] + fftIm[i] * fftIm[i] - power[i]) * a;

        // the pair of tones: best sum of the power around offset +- shift/2
        double binHz = fs / FFT, range = searchHz();
        int half = Math.max(1, (int) Math.round(baud / 2 / binHz));
        double best = -1;
        int bestK = 0;
        int kr = (int) Math.ceil(range / binHz);
        for (int k = -kr; k <= kr; k++) {
            double o = k * binHz;
            double sc = band(o + shift / 2, half) + band(o - shift / 2, half);
            if (sc > best) {
                best = sc;
                bestK = k;
            }
        }
        double floor = median(shift / 2 + range + 4 * baud);
        double pairSnr = floor > 0 ? best / (2 * (2 * half + 1) * floor) : 0;
        if (pairSnr > TONE_SNR_MIN && spectra >= 8) {
            double o = bestK * binHz;
            double hi = peak(o + shift / 2, half), lo = peak(o - shift / 2, half);
            double target = (hi + lo) / 2;
            afc += (target - afc) * 0.3;
            afc = Math.max(-range, Math.min(range, afc));
            setMixer();
            toneSnr = pairSnr;
            boolean rev = shown == reverse;
            markHz = center + (rev ? lo : hi);
            spaceHz = center + (rev ? hi : lo);
        } else {
            toneSnr = pairSnr;
            markHz = spaceHz = Double.NaN;
        }
    }

    private double powerAt(int k) {
        return power[k & (FFT - 1)];
    }

    /** Sum of the power within +-half bins of frequency f (Hz from the centre). */
    private double band(double f, int half) {
        int c = (int) Math.round(f / (fs / FFT));
        double s = 0;
        for (int k = c - half; k <= c + half; k++) s += powerAt(k);
        return s;
    }

    /** Frequency of the strongest bin near f, refined between bins. */
    private double peak(double f, int half) {
        double binHz = fs / FFT;
        int c = (int) Math.round(f / binHz), b = c;
        for (int k = c - half; k <= c + half; k++) if (powerAt(k) > powerAt(b)) b = k;
        double l = powerAt(b - 1), m = powerAt(b), r = powerAt(b + 1);
        double d = l - 2 * m + r;
        double frac = d < 0 ? 0.5 * (l - r) / d : 0;
        return (b + Math.max(-0.5, Math.min(0.5, frac))) * binHz;
    }

    private double median(double span) {
        int k = (int) Math.ceil(span / (fs / FFT));
        double[] v = new double[2 * k + 1];
        for (int i = -k; i <= k; i++) v[i + k] = powerAt(i);
        java.util.Arrays.sort(v);
        return v[k];
    }

    /** In-place radix-2 FFT. */
    private static void fft(double[] re, double[] im) {
        int len = re.length;
        for (int i = 1, j = 0; i < len; i++) {
            int bit = len >> 1;
            for (; (j & bit) != 0; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) {
                double t = re[i]; re[i] = re[j]; re[j] = t;
                t = im[i]; im[i] = im[j]; im[j] = t;
            }
        }
        for (int size = 2; size <= len; size <<= 1) {
            double ang = -2 * Math.PI / size, wr = Math.cos(ang), wi = Math.sin(ang);
            for (int i = 0; i < len; i += size) {
                double cr = 1, ci = 0;
                for (int k = 0; k < size / 2; k++) {
                    int p = i + k, q = p + size / 2;
                    double xr = re[q] * cr - im[q] * ci, xi = re[q] * ci + im[q] * cr;
                    re[q] = re[p] - xr; im[q] = im[p] - xi;
                    re[p] += xr; im[p] += xi;
                    double t = cr * wr - ci * wi;
                    ci = cr * wi + ci * wr;
                    cr = t;
                }
            }
        }
    }

    // ------------------------------------------------------------------ results

    /** Text decoded since the last call (letters, figures, '\n'). */
    public String takeText() {
        String s = out.toString();
        out.setLength(0);
        return s;
    }

    /** Mixer correction found by the frequency search, Hz. */
    public double offsetHz() {
        return afc;
    }

    /** Measured audio frequency of mark / space, NaN while no tone pair is found. */
    public double markHz() {
        return markHz;
    }

    public double spaceHz() {
        return spaceHz;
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
    public boolean reversed() {
        return shown == reverse;
    }

    /** Power of the tone pair over the noise around it (linear). */
    public double toneSnr() {
        return toneSnr;
    }

    /** Tuning display: SPEC_BINS values in dB over the median, from center - SPEC_SPAN/2 upwards. */
    public void spectrum(float[] dst) {
        double binHz = fs / FFT, floor = Math.max(median(SPEC_SPAN / 2), 1e-20);
        for (int i = 0; i < SPEC_BINS; i++) {
            double f0 = -SPEC_SPAN / 2 + i * SPEC_SPAN / SPEC_BINS;
            int k0 = (int) Math.floor(f0 / binHz), k1 = (int) Math.floor((f0 + SPEC_SPAN / SPEC_BINS) / binHz);
            double p = 0;
            for (int k = k0; k <= Math.max(k0, k1); k++) p = Math.max(p, powerAt(k));
            dst[i] = p > 0 ? (float) (10 * Math.log10(p / floor)) : 0f;
        }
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
            else if (!open && quality > SQUELCH_OPEN && toneSnr > TONE_SNR_MIN) open = true;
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
