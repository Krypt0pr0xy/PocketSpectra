// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.rtty;

/**
 * Two-tone FSK on the audio of an SSB receiver (RTTY, NAVTEX), as soft values: one matched filter
 * (moving sum over one bit) per tone; automatic threshold correction (each tone's magnitude is
 * scaled between its own noise floor and peak, so a faded tone still decides). The spectrum finds
 * the two tones up to [#searchHz()] off and pulls the mixer onto them.
 */
public abstract class FskTones extends AudioBaseband {
    float toneSnrMin = 4f;                        // tone power over the median of the spectrum

    double baud = 45.45, shift = 170;
    int n;                                       // samples per bit
    // tone filters (moving sums over one bit)
    private double[] mRe, mIm, sRe, sIm;
    private double mSumRe, mSumIm, sSumRe, sSumIm;
    private int ring;
    private double tmRe = 1, tmIm = 0, tStepRe, tStepIm;
    // threshold correction
    private double mEnv, mNoise, sEnv, sNoise, attack, decay, floorRate;
    double toneSnr;
    private double markHz = Double.NaN, spaceHz = Double.NaN;
    private float prevV;

    FskTones(double rate) {
        super(rate);
    }

    /** One soft value per baseband sample: -1 (lower tone) to 1 (upper tone); prev is the one before. */
    abstract void value(float v, float prev);

    /** Whether mark is the lower tone (only for the display). */
    public abstract boolean reversed();

    /** How far off the tones are looked for, Hz either way (less than half the shift for narrow shifts). */
    public final double searchHz() {
        return Math.min(100, Math.max(30, shift * 0.6));
    }

    /** Baud rate and shift; forgets the signal. */
    final void setupTones(double baud, double shift) {
        this.baud = baud;
        this.shift = shift;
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
        toneSnr = 0;
        markHz = spaceHz = Double.NaN;
        resetSearch();
    }

    @Override
    final void sample(double re, double im) {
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

        value(v, prevV);
        prevV = v;
    }

    // ------------------------------------------------------------------ frequency search

    @Override
    final void searched() {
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
        if (pairSnr > toneSnrMin && spectra >= 8) {
            double o = bestK * binHz;
            double hi = peak(o + shift / 2, half), lo = peak(o - shift / 2, half);
            double target = (hi + lo) / 2;
            afc += (target - afc) * 0.3;
            afc = Math.max(-range, Math.min(range, afc));
            setMixer();
            toneSnr = pairSnr;
            boolean rev = reversed();
            markHz = center + (rev ? lo : hi);
            spaceHz = center + (rev ? hi : lo);
        } else {
            toneSnr = pairSnr;
            markHz = spaceHz = Double.NaN;
        }
    }

    /** Measured audio frequency of mark / space, NaN while no tone pair is found. */
    public final double markHz() {
        return markHz;
    }

    public final double spaceHz() {
        return spaceHz;
    }

    /** Power of the tone pair over the noise around it (linear). */
    public final double toneSnr() {
        return toneSnr;
    }
}
