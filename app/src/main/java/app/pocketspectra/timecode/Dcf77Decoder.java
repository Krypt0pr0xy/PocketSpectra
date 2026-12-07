// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.timecode;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * DCF77 receiver on audio that carries the 77.5 kHz carrier as a tone: the analog receiver in CW
 * puts it at its 700 Hz BFO, and its raw audio tap (before the AGC) keeps the amplitude.
 *
 * <p>Signal (PTB, "DCF77 amplitude modulation" and "carrier frequency", ptb.de, read 2026-11-30):
 * carrier 77.5 kHz; at the start of every second the amplitude drops to about 15 % for 0.1 s
 * (bit 0) or 0.2 s (bit 1), in phase with the carrier; the last second of each minute has no
 * reduction and marks the start of the next minute. The pseudo-random phase modulation is not
 * used here.
 *
 * <p>Steps: mix the tone to 0 Hz and decimate to 1 kHz; find the carrier with a 4096-point
 * spectrum (tolerates tuning errors up to ±250 Hz) and follow it; envelope in a ±20 Hz filter;
 * fold the envelope of many seconds into one second (profile) and take the falling edge of the
 * always-present first 100 ms as the second clock, which then moves at most 2 ms per second;
 * per second compare the level at 25-80 ms (always low) and 125-180 ms (low only for a 1) with
 * the full carrier at 300-950 ms. The minute marker is the second without a reduction; the time
 * code is in {@link Dcf77Code}.
 */
public final class Dcf77Decoder {
    public static final double TONE_HZ = 700;  // CW BFO of the analog receiver (analog_rx.cpp)
    static final int ENV_RATE = 1000;
    static final int FFT_N = 4096;              // 4.1 s per spectrum, 0.24 Hz bins
    static final double SEARCH_HZ = 250;        // half the CW channel
    static final int MA = 16;                   // two 16 ms moving averages: ±20 Hz around the carrier
    static final int DELAY_MS = MA - 1 + 1;     // group delay of both averages and the decimator
    static final int RING = 4096;
    static final double CARRIER_SNR = Math.pow(10, 1.2);  // peak over the median bin: 12 dB

    private final int rate, dec;
    private long samples;
    // mixer to 0 Hz and two moving sums over one output period (CIC of order 2)
    private double oRe = 1, oIm = 0;
    private final double sRe, sIm;
    private int oCount;
    private final double[] b1re, b1im, b2re, b2im;
    private double s1re, s1im, s2re, s2im;
    private int bi;
    // carrier search
    private final double[] fRe = new double[FFT_N], fIm = new double[FFT_N], spec = new double[FFT_N], win = new double[FFT_N];
    private int fFill, specCount;
    private boolean carrier;
    private double carrierHz, snrDb = Double.NaN;
    // envelope
    private double nPhase;
    private final double[] m1re = new double[MA], m1im = new double[MA], m2re = new double[MA], m2im = new double[MA];
    private double a1re, a1im, a2re, a2im;
    private int mi;
    private final double[] env = new double[RING];
    private long n;  // envelope samples (1 kHz)
    // second clock
    private final double[] prof = new double[ENV_RATE], block = new double[ENV_RATE];
    private int profCount, stable, lastPhase = -1000, phase = -1, jumps;
    private double depth;
    private boolean locked, clock;
    private long nextEdge;
    private double hRef, lowRef = 0.2;
    // minute
    private long sec;
    private final byte[] frame = new byte[61];
    private final float[] quality = new float[61];
    private int frameLen;
    private boolean minuteSync;
    private final Dcf77Code.Chain chain = new Dcf77Code.Chain();
    private Dcf77Code.Minute last, confirmed;
    private boolean lastConfirmed;
    private long confStart, lastMinuteSec = -1, confSec = -1;
    private final List<Decoded> out = new ArrayList<>();

    /** A decoded minute, whether it was confirmed, and the input sample at which it begins. */
    public static final class Decoded {
        public final Dcf77Code.Minute minute;
        public final boolean confirmed;
        public final long startSample;
        Decoded(Dcf77Code.Minute m, boolean c, long s) { minute = m; confirmed = c; startSample = s; }
    }

    /** Audio at [rate] (a multiple of 1000) with the carrier near [toneHz]. */
    public Dcf77Decoder(int rate, double toneHz) {
        if (rate % ENV_RATE != 0) throw new IllegalArgumentException("rate");
        this.rate = rate;
        dec = rate / ENV_RATE;
        double w = -2 * Math.PI * toneHz / rate;
        sRe = Math.cos(w);
        sIm = Math.sin(w);
        b1re = new double[dec]; b1im = new double[dec]; b2re = new double[dec]; b2im = new double[dec];
        for (int i = 0; i < FFT_N; i++) win[i] = 0.5 - 0.5 * Math.cos(2 * Math.PI * i / FFT_N);
    }

    public Dcf77Decoder() { this(48000, TONE_HZ); }

    /** Feeds audio samples. */
    public void process(float[] x, int off, int len) {
        for (int i = off; i < off + len; i++) {
            double v = x[i];
            double re = v * oRe, im = v * oIm;
            double t = oRe * sRe - oIm * sIm;
            oIm = oRe * sIm + oIm * sRe;
            oRe = t;
            if (++oCount == 4096) {  // keep the oscillator on the unit circle
                oCount = 0;
                double g = 1 / Math.hypot(oRe, oIm);
                oRe *= g;
                oIm *= g;
            }
            s1re += re - b1re[bi]; s1im += im - b1im[bi];
            b1re[bi] = re; b1im[bi] = im;
            s2re += s1re - b2re[bi]; s2im += s1im - b2im[bi];
            b2re[bi] = s1re; b2im[bi] = s1im;
            samples++;
            if (++bi == dec) {
                bi = 0;
                double g = 1.0 / ((double) dec * dec);
                atEnvRate(s2re * g, s2im * g);
            }
        }
    }

    private void atEnvRate(double re, double im) {
        fRe[fFill] = re;
        fIm[fFill] = im;
        if (++fFill == FFT_N) {
            fFill = 0;
            search();
        }
        double e = 0;
        if (carrier || clock) {
            nPhase -= 2 * Math.PI * carrierHz / ENV_RATE;
            if (nPhase < -Math.PI) nPhase += 2 * Math.PI;
            if (nPhase > Math.PI) nPhase -= 2 * Math.PI;
            double c = Math.cos(nPhase), s = Math.sin(nPhase);
            double zr = re * c - im * s, zi = re * s + im * c;
            a1re += zr - m1re[mi]; a1im += zi - m1im[mi];
            m1re[mi] = zr; m1im[mi] = zi;
            a2re += a1re - m2re[mi]; a2im += a1im - m2im[mi];
            m2re[mi] = a1re; m2im[mi] = a1im;
            if (++mi == MA) mi = 0;
            e = Math.hypot(a2re, a2im) / (MA * MA);
        }
        env[(int) (n & (RING - 1))] = e;
        n++;
        if (n % ENV_RATE == 0) profile();
        while (clock && n >= nextEdge + ENV_RATE + 30) second();
    }

    // ------------------------------------------------------------------ carrier

    private void search() {
        double[] re = new double[FFT_N], im = new double[FFT_N];
        for (int i = 0; i < FFT_N; i++) {
            re[i] = fRe[i] * win[i];
            im[i] = fIm[i] * win[i];
        }
        fft(re, im);
        specCount++;
        for (int i = 0; i < FFT_N; i++) {
            double p = re[i] * re[i] + im[i] * im[i];
            spec[i] = specCount == 1 ? p : 0.5 * spec[i] + 0.5 * p;
        }
        int k = (int) (SEARCH_HZ * FFT_N / ENV_RATE);
        double[] band = new double[2 * k + 1];
        int best = 0;
        for (int j = -k; j <= k; j++) {
            double p = spec[j & (FFT_N - 1)];
            band[j + k] = p;
            if (p > spec[best & (FFT_N - 1)]) best = j;
        }
        Arrays.sort(band);
        double median = band[k];
        double peak = spec[best & (FFT_N - 1)];
        double ratio = median > 0 ? peak / median : 0;
        boolean found = ratio > CARRIER_SNR;
        if (found) {
            double a = spec[(best - 1) & (FFT_N - 1)], c = spec[(best + 1) & (FFT_N - 1)];
            double d = a - 2 * peak + c;
            double frac = d < 0 ? Math.max(-0.5, Math.min(0.5, 0.5 * (a - c) / d)) : 0;
            double hz = (best + frac) * ENV_RATE / FFT_N;
            if (!carrier || Math.abs(hz - carrierHz) > 0.5) carrierHz = hz;
        }
        carrier = found;
        // carrier over the noise in the envelope filter: median of exponential bins = 0.69 x mean,
        // Hann bin 0.37 Hz, two 16 ms averages pass 42 Hz of noise. Tops out near 25 dB: the phase
        // modulation spreads 7 % of the power over ±650 Hz and counts as noise here.
        snrDb = ratio > 0 ? 10 * Math.log10(ratio * Math.log(2) * 1.5 * ENV_RATE / FFT_N / 41.7) : Double.NaN;
    }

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
            double w = -2 * Math.PI / size;
            for (int i = 0; i < len; i += size) {
                for (int j = 0; j < size / 2; j++) {
                    double c = Math.cos(w * j), s = Math.sin(w * j);
                    int a = i + j, b = a + size / 2;
                    double tr = re[b] * c - im[b] * s, ti = re[b] * s + im[b] * c;
                    re[b] = re[a] - tr; im[b] = im[a] - ti;
                    re[a] += tr; im[a] += ti;
                }
            }
        }
    }

    // ------------------------------------------------------------------ second clock

    /** Once per second: folds the last second into the profile and finds the falling edge in it. */
    private void profile() {
        long start = n - ENV_RATE;  // a multiple of 1000: profile index = envelope index mod 1000
        for (int i = 0; i < ENV_RATE; i++) block[i] = env[(int) ((start + i) & (RING - 1))];
        double[] sorted = block.clone();
        Arrays.sort(sorted);
        double med = sorted[ENV_RATE / 2];
        if (!carrier || med <= 0) {
            stable = 0;
            locked = false;
            return;
        }
        profCount = Math.min(profCount + 1, 20);
        double a = 1.0 / profCount;  // running mean at first, then about 20 s of memory
        for (int i = 0; i < ENV_RATE; i++) prof[i] += a * (Math.min(block[i] / med, 2) - prof[i]);
        // edge at c: full carrier in [c-170, c-20), reduced in [c+20, c+90)
        double[] cum = new double[2 * ENV_RATE + 1];
        for (int i = 0; i < 2 * ENV_RATE; i++) cum[i + 1] = cum[i] + prof[i % ENV_RATE];
        int best = 0;
        double bestScore = -1e9, bestHi = 0;
        for (int c = ENV_RATE; c < 2 * ENV_RATE; c++) {
            double hi = (cum[c - 20] - cum[c - 170]) / 150;
            double lo = (cum[c + 90 - ENV_RATE] - cum[c + 20 - ENV_RATE]) / 70;  // same, one period earlier
            double score = hi - lo;
            if (score > bestScore) {
                bestScore = score;
                bestHi = hi;
                best = c - ENV_RATE;
            }
        }
        depth = bestHi > 0 ? bestScore / bestHi : 0;
        int d = Math.floorMod(best - lastPhase + ENV_RATE / 2, ENV_RATE) - ENV_RATE / 2;
        stable = Math.abs(d) <= 10 ? stable + 1 : 0;
        lastPhase = best;
        phase = best;
        locked = depth > 0.35 && stable >= 3 && profCount >= 5;
        if (locked && !clock) {
            clock = true;
            long e = n - Math.floorMod(n - phase, ENV_RATE);  // the latest edge
            nextEdge = e - ENV_RATE;  // its second has passed already
        }
    }

    private double mean(long from, int len, double clip) {
        double s = 0;
        for (long i = from; i < from + len; i++) s += Math.min(env[(int) (i & (RING - 1))], clip);
        return s / len;
    }

    /** Classifies the second that starts at nextEdge and moves the clock to the next edge. */
    private void second() {
        long e = nextEdge;
        double clip = hRef > 0 ? 2.5 * hRef : Double.MAX_VALUE;  // impulses
        double h = mean(e + 300, 650, clip), lw = mean(e + 25, 55, clip), m = mean(e + 125, 55, clip);
        byte sym = Dcf77Code.UNCLEAR;
        float q = 0;
        if (locked && h > 0) {
            hRef = hRef == 0 ? h : hRef + 0.1 * (h - hRef);
            double mid = (lowRef + 1) / 2, half = (1 - lowRef) / 2;
            double pulse = (mid - lw / h) / half;     // +1: reduced, -1: full carrier
            if (pulse < -0.4) {
                sym = Dcf77Code.MARK;
                q = (float) Math.min(1, -pulse);
            } else if (pulse > 0) {
                if (pulse > 0.4) lowRef += 0.05 * (Math.max(0, Math.min(0.6, lw / h)) - lowRef);
                // the bit is always decided: parities, the date checks and the confirmation over
                // two minutes catch the errors; the quality shows how sure it was
                double bit = (mid - m / h) / half;    // +1: still reduced (1), -1: back up (0)
                sym = bit > 0 ? Dcf77Code.ONE : Dcf77Code.ZERO;
                q = (float) Math.min(1, Math.min(Math.abs(bit), pulse));
            }
        }
        emit(sym, q, e);
        // follow the profile's edge slowly; a jump only if it stays away for 3 s
        long target = e + ENV_RATE;
        int d = Math.floorMod(phase - (int) Math.floorMod(target, (long) ENV_RATE) + ENV_RATE / 2, ENV_RATE) - ENV_RATE / 2;
        if (locked && Math.abs(d) > 40) {
            if (++jumps >= 3) {
                target += d;
                jumps = 0;
                chain.fail();
                frameLen = 0;
                minuteSync = false;
            }
        } else {
            jumps = 0;
            if (locked) target += Math.max(-2, Math.min(2, d));
        }
        nextEdge = target;
    }

    private void emit(byte sym, float q, long edge) {
        sec++;
        if (sym == Dcf77Code.MARK) {
            if (minuteSync && (frameLen == 59 || frameLen == 60)) {
                Dcf77Code.Minute m = Dcf77Code.decode(frame, frameLen);
                if (m != null) {
                    boolean ok = chain.add(m, sec, frameLen)
                        && Dcf77Code.accept(confirmed, confSec, m, sec, chain.run());
                    last = m;
                    lastConfirmed = ok;
                    lastMinuteSec = sec;
                    if (ok) {
                        confirmed = m;
                        confStart = edge + ENV_RATE;  // the minute begins with the next second
                        confSec = sec;
                    }
                    out.add(new Decoded(m, ok, (edge + ENV_RATE - DELAY_MS) * dec));
                } else chain.fail();
            } else if (minuteSync) chain.fail();
            minuteSync = true;
            frameLen = 0;
            return;
        }
        if (frameLen < frame.length) {
            frame[frameLen] = sym;
            quality[frameLen] = q;
            frameLen++;
        } else {
            minuteSync = false;  // a marker was missed
            frameLen = 0;
            chain.fail();
        }
    }

    // ------------------------------------------------------------------ results

    /** Minutes decoded since the last call (confirmed or not). */
    public List<Decoded> takeMinutes() {
        List<Decoded> r = new ArrayList<>(out);
        out.clear();
        return r;
    }

    public long samples() { return samples; }
    /** A carrier was found in the last spectrum. */
    public boolean carrier() { return carrier; }
    /** Carrier offset from the expected tone in Hz (tuning error). */
    public double offsetHz() { return carrierHz; }
    /** Carrier over the noise in the ±20 Hz envelope filter, dB. */
    public double snrDb() { return snrDb; }
    /** The second clock follows the reductions. */
    public boolean locked() { return locked; }
    /** Carrier level left during a reduction, measured (PTB: about 15 %). */
    public double lowLevel() { return lowRef; }
    /** The minute marker was seen and seconds are counted from it. */
    public boolean minuteSync() { return minuteSync; }
    /** Second marks of the current minute so far ({@link Dcf77Code} symbols). */
    public int frame(byte[] sym, float[] q) {
        System.arraycopy(frame, 0, sym, 0, frameLen);
        if (q != null) System.arraycopy(quality, 0, q, 0, frameLen);
        return frameLen;
    }
    /** The last decoded minute (maybe unconfirmed), null before the first. */
    public Dcf77Code.Minute lastMinute() { return last; }
    public boolean lastConfirmed() { return lastConfirmed; }
    /** The last confirmed minute, null before the first. */
    public Dcf77Code.Minute confirmed() { return confirmed; }
    /** Seconds since the last minute decoded (confirmed or not), -1 before the first. */
    public long secondsSinceLastMinute() { return lastMinuteSec < 0 ? -1 : sec - lastMinuteSec; }
    /** Minutes since the last confirmation (0 while every minute is confirmed). */
    public long minutesSinceConfirmed() { return confirmed == null ? -1 : (sec - confSec) / 60; }

    /**
     * The decoded UTC time in ms at input sample [sample], counted on from the last confirmed
     * minute; Long.MIN_VALUE before the first confirmation. Corrected for this decoder's filter
     * delay, not for the receiver's.
     */
    public long timeAtSample(long sample) {
        if (confirmed == null) return Long.MIN_VALUE;
        double envIndex = (double) sample / dec;
        return confirmed.utcMillis() + Math.round(envIndex - (confStart - DELAY_MS));
    }
}
