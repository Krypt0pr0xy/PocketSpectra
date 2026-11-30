// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.fax;

/**
 * HF radiofax (weather fax, WEFAX) decoder: 120 lines per minute, index of cooperation 576 (288
 * is recognised by its start tone).
 *
 * Input: the audio of an SSB receiver in USB, tuned 1.9 kHz below the assigned frequency, at any
 * sample rate. The picture is frequency modulated on a 1900 Hz subcarrier: black 1500 Hz, white
 * 2300 Hz. A transmission is
 *
 *   start tone (black/white alternating at 300 Hz, IOC 288: 675 Hz, about 5 s)
 *   | phasing (about 30 s of lines in one level with a short pulse of the other, marking the line start)
 *   | picture, 2 lines per second | stop tone (alternating at 450 Hz, about 5 s) | black
 *
 * The subcarrier is mixed to 0 Hz, filtered, and its frequency sampled WIDTH times per line.
 * That stream is searched for the tones and the phasing lines, and stored as a FaxPicture from
 * the first picture line. A picture can also be started and ended by hand; then the left edge is
 * wherever reception began and is moved when the picture is rendered. The line clock is the
 * sample clock: an error of the receiver's clock slants the picture, also corrected when rendering.
 *
 * Pure Java (no Android classes) so it can be tested on a PC.
 */
public final class FaxDecoder {
    /** Samples per line: pi * 576, the width in pixels of an IOC 576 picture with square pixels. */
    public static final int WIDTH = 1810;
    /** A longer picture is cut here and continued as the next one (25 minutes). */
    public static final int MAX_LINES = 3000;
    /** States: waiting for a start tone, start tone heard (waiting for the picture), picture coming in. */
    public static final int IDLE = 0, PHASING = 1, RECEIVING = 2;

    private static final double CENTER_HZ = 1900, PIXEL_RATE = WIDTH * 2.0;  // 120 lines per minute
    private static final int TONE_WIN = WIDTH / 2;           // 0.25 s
    private static final double[] TONES = {300, 675, 450};   // start IOC 576, start IOC 288, stop
    private static final int STOP = 2;
    private static final int TONE_RUN = 6;                   // windows in a row: 1.5 s of tone
    private static final float TONE_SHARE = 0.3f, TONE_SHARE_IN_PICTURE = 0.5f;  // of the signal power
    private static final float TONE_MIN_RMS_HZ = 150f;       // the tones swing +-400 Hz
    private static final int PHASING_LINES = 4, PHASING_LINES_NO_TONE = 10;
    private static final int PHASING_TIMEOUT = 90;           // lines: 45 s after the start tone
    private static final float QUALITY_MIN = 0.8f;           // share of samples within the fax band
    private static final int LOST_LINES = 120;               // 60 s without signal end a picture
    private static final int MIN_LINES = 40, MIN_LINES_MANUAL = 10;

    // FM demodulation: mix 1900 Hz to 0, lowpass I/Q, decimate, phase difference
    private final double oscStep;
    private double oscPhase;
    private final float[] lp;
    private final float[] histI, histQ;
    private int histPos;
    private final int decim;
    private int decimCount;
    private final double fd;            // rate after decimation
    private double prevI, prevQ;
    // resampler to WIDTH samples per line
    private final double pixelStep;
    private double pixelPhase;
    private double acc;
    private int accN;
    private float lastHz;

    // tone detector on the frequency stream
    private final float[][] toneCos = new float[TONES.length][TONE_WIN], toneSin = new float[TONES.length][TONE_WIN];
    private final double[] toneCosSum = new double[TONES.length], toneSinSum = new double[TONES.length];
    private final double[] toneC = new double[TONES.length], toneS = new double[TONES.length];
    private double toneSum, toneSq;
    private int toneN;
    private int lastTone = -1, toneRun;
    private double toneMeanSum;

    // line-sized chunks: phasing pulse and signal quality
    private final float[] chunk = new float[WIDTH];
    private final float[] smooth = new float[WIDTH];
    private int chunkN;
    private int inBand;
    private int phaseRun, phaseMiss, phasePos;
    private float phaseMid;
    private boolean pulseWhite, phaseWhite;  // polarity of the pulse just seen / of the phasing lines
    private boolean locked;
    private int phasingChunks;
    private final float[] recentQuality = new float[8];
    private int lostLines;

    private int state = IDLE;
    private long pixelCount;
    private long pictureStart;          // pixelCount at the first stored sample of `picture`
    private FaxPicture picture;
    private FaxPicture finished;
    private float offsetHz;             // tuning error, kept from one picture to the next

    public FaxDecoder(double sampleRate) {
        oscStep = 2 * Math.PI * CENTER_HZ / sampleRate;
        decim = Math.max(1, (int) (sampleRate / 11000));
        fd = sampleRate / decim;
        // windowed-sinc lowpass (Hamming), -6 dB at 1000 Hz: the deviation of +-400 Hz and the
        // picture detail an SSB filter of 3 kHz lets through
        int n = (int) Math.round(sampleRate / 1000.0 * 3) | 1;
        lp = new float[n];
        double sum = 0;
        for (int i = 0; i < n; i++) {
            double x = i - (n - 1) / 2.0, fc = 1000.0 / sampleRate;
            double sinc = x == 0 ? 2 * fc : Math.sin(2 * Math.PI * fc * x) / (Math.PI * x);
            lp[i] = (float) (sinc * (0.54 - 0.46 * Math.cos(2 * Math.PI * i / (n - 1))));
            sum += lp[i];
        }
        for (int i = 0; i < n; i++) lp[i] /= (float) sum;
        histI = new float[n];
        histQ = new float[n];
        pixelStep = PIXEL_RATE / fd;
        for (int k = 0; k < TONES.length; k++) {
            for (int i = 0; i < TONE_WIN; i++) {
                double a = 2 * Math.PI * TONES[k] * i / PIXEL_RATE;
                toneCos[k][i] = (float) Math.cos(a);
                toneSin[k][i] = (float) Math.sin(a);
                toneCosSum[k] += toneCos[k][i];
                toneSinSum[k] += toneSin[k][i];
            }
        }
    }

    public int state() { return state; }

    /** The picture coming in (state RECEIVING), else null. */
    public FaxPicture picture() { return state == RECEIVING ? picture : null; }

    /** A picture that ended since the last call, else null. */
    public FaxPicture takeFinished() {
        FaxPicture p = finished;
        finished = null;
        return p;
    }

    /** Starts a picture now, without start tone and phasing; the left edge is set when rendering. */
    public void startNow() {
        if (state == RECEIVING) finish(0);
        begin(576, true);
        picture.setOffset(offsetHz);
        state = RECEIVING;
    }

    /** Ends the picture coming in (or the wait for one after a start tone). */
    public void stopNow() {
        if (state == RECEIVING) finish(0, MIN_LINES_MANUAL);
        toIdle();
    }

    public void process(float[] audio, int off, int n) {
        final int taps = lp.length;
        for (int s = off; s < off + n; s++) {
            float x = audio[s];
            histI[histPos] = x * (float) Math.cos(oscPhase);
            histQ[histPos] = -x * (float) Math.sin(oscPhase);
            if (++histPos == taps) histPos = 0;
            oscPhase += oscStep;
            if (oscPhase > Math.PI) oscPhase -= 2 * Math.PI;
            if (++decimCount < decim) continue;
            decimCount = 0;
            double i = 0, q = 0;
            int p = histPos;
            for (int t = 0; t < taps; t++) {
                i += lp[t] * histI[p];
                q += lp[t] * histQ[p];
                if (++p == taps) p = 0;
            }
            boolean signal = i * i + q * q > 1e-12;  // digital silence has no frequency
            double hz = signal ? Math.atan2(q * prevI - i * prevQ, i * prevI + q * prevQ) * fd / (2 * Math.PI) : 0;
            prevI = i;
            prevQ = q;
            acc += hz;
            accN++;
            if (signal && Math.abs(hz - offsetHz) < 500) inBandAcc++;
            pixelPhase += pixelStep;
            while (pixelPhase >= 1) {
                pixelPhase -= 1;
                if (accN > 0) {
                    lastHz = (float) (acc / accN);
                    lastInBand = inBandAcc * 2 > accN;
                    acc = 0;
                    accN = 0;
                    inBandAcc = 0;
                }
                pixel(lastHz, lastInBand);
            }
        }
    }

    private int inBandAcc;
    private boolean lastInBand;

    private void pixel(float hz, boolean good) {
        pixelCount++;
        if (picture != null) picture.append(hz);
        if (good) inBand++;
        for (int k = 0; k < TONES.length; k++) {
            toneC[k] += hz * toneCos[k][toneN];
            toneS[k] += hz * toneSin[k][toneN];
        }
        toneSum += hz;
        toneSq += (double) hz * hz;
        if (++toneN == TONE_WIN) toneWindow();
        chunk[chunkN] = hz;
        if (++chunkN == WIDTH) {
            chunkN = 0;
            lineChunk();
        }
        if (state == RECEIVING && picture.samples() >= WIDTH * MAX_LINES) {
            // full: this one is done, the next continues on the same line raster
            boolean manual = picture.manual;
            int ioc = picture.ioc;
            finish(0);
            begin(ioc, manual);
            picture.setOffset(offsetHz);
            state = RECEIVING;
        }
    }

    /** A quarter second of the frequency stream: is it one of the three tones? */
    private void toneWindow() {
        double mean = toneSum / TONE_WIN, power = toneSq - TONE_WIN * mean * mean;
        int best = -1;
        float share = state == RECEIVING ? TONE_SHARE_IN_PICTURE : TONE_SHARE;
        if (power / TONE_WIN > TONE_MIN_RMS_HZ * TONE_MIN_RMS_HZ) {
            double bestPower = share * power;
            for (int k = 0; k < TONES.length; k++) {
                double c = toneC[k] - mean * toneCosSum[k], s = toneS[k] - mean * toneSinSum[k];
                double p = 2 * (c * c + s * s) / TONE_WIN;
                if (p > bestPower) {
                    bestPower = p;
                    best = k;
                }
            }
        }
        for (int k = 0; k < TONES.length; k++) toneC[k] = toneS[k] = 0;
        toneSum = toneSq = 0;
        toneN = 0;
        if (best >= 0 && best == lastTone) {
            toneRun++;
        } else {
            toneRun = best >= 0 ? 1 : 0;
            toneMeanSum = 0;
        }
        lastTone = best;
        if (best < 0) return;
        toneMeanSum += mean;
        if (toneRun < TONE_RUN) return;
        // black and white take turns evenly in a tone: its mean is the centre frequency as received
        float centre = (float) (toneMeanSum / toneRun);
        int toneSamples = (toneRun + 1) * TONE_WIN;
        if (best == STOP) {
            if (toneRun != TONE_RUN) return;
            if (state == RECEIVING) {
                if (picture.manual) picture.setOffset(centre);
                offsetHz = centre;
                finish(toneSamples);
            }
            toIdle();
        } else if (toneRun == TONE_RUN) {
            if (state == RECEIVING) finish(toneSamples);
            toIdle();
            offsetHz = centre;
            begin(best == 1 ? 288 : 576, false);
            state = PHASING;
        } else if (state == PHASING && !locked) {
            offsetHz = centre;   // the tone goes on: a better mean, and the wait starts after it
            phasingChunks = 0;
        }
    }

    /** One line length of the stream (not aligned to the lines): phasing pulse, signal quality. */
    private void lineChunk() {
        float quality = inBand / (float) WIDTH;
        inBand = 0;
        System.arraycopy(recentQuality, 1, recentQuality, 0, recentQuality.length - 1);
        recentQuality[recentQuality.length - 1] = quality;
        if (state == RECEIVING) {
            if (picture.manual) return;
            lostLines = quality < QUALITY_MIN ? lostLines + 1 : 0;
            if (lostLines >= LOST_LINES) {
                finish(lostLines * WIDTH);
                toIdle();
            }
            return;
        }
        int pos = phasingPulse();
        // a picture line with a margin where the pulse was (e.g. black on white phasing) is no phasing line
        if (pos >= 0 && phaseRun > 0 && pulseWhite == phaseWhite && Math.abs(Math.floorMod(pos - phasePos + WIDTH / 2, WIDTH) - WIDTH / 2) <= 8) {
            phaseRun++;
            phaseMiss = 0;
            phasePos = pos;
        } else if (pos >= 0 && !locked) {
            phaseRun = 1;
            phasePos = pos;
            phaseWhite = pulseWhite;
        } else {
            phaseMiss++;
            if (!locked) phaseRun = 0;
        }
        if (!locked && phaseRun >= (state == PHASING ? PHASING_LINES : PHASING_LINES_NO_TONE)) {
            locked = true;
            offsetHz = phaseMid;
            if (state == IDLE) {  // start tone missed: the phasing lines alone start a picture
                begin(576, false);
                state = PHASING;
            }
        }
        if (state != PHASING) return;
        phasingChunks++;
        if (locked && phaseMiss >= 2) {
            // the picture began in the chunk before this one; its lines start at the pulse
            long first = pixelCount - 3L * WIDTH + phasePos;
            while (first < pictureStart) first += WIDTH;
            startPicture((int) (first - pictureStart));
        } else if (phasingChunks >= PHASING_TIMEOUT) {
            float q = 0;
            for (float v : recentQuality) q += v / recentQuality.length;
            if (locked) startPicture((int) Math.floorMod(pixelCount + phasePos - pictureStart, (long) WIDTH));
            else if (q >= QUALITY_MIN) startPicture(0);  // a signal, but no phasing seen: edge unknown
            else toIdle();
        }
    }

    /**
     * Looks at the chunk as a phasing line: one level all along, except one pulse of 2 to 12 %
     * of the line in the other. Returns where the pulse starts in the chunk, -1 if it is none.
     */
    private int phasingPulse() {
        final int box = 9;
        double sum = 0, mean = 0;
        for (int i = 0; i < WIDTH; i++) mean += chunk[i] / WIDTH;
        for (int i = 0; i < box; i++) sum += chunk[i];
        float max = -1e9f, min = 1e9f;
        int maxAt = 0, minAt = 0;
        for (int i = 0; i < WIDTH; i++) {  // circular moving average, centred
            int c = (i + box / 2) % WIDTH;
            smooth[c] = (float) (sum / box);
            sum += chunk[(i + box) % WIDTH] - chunk[i];
        }
        // the pulse is where a window of 2 % of the line is farthest from the mean
        final int win = WIDTH / 50;
        sum = 0;
        for (int i = 0; i < win; i++) sum += chunk[i];
        for (int i = 0; i < WIDTH; i++) {
            float v = (float) (sum / win);
            if (v > max) { max = v; maxAt = i + win / 2; }
            if (v < min) { min = v; minAt = i + win / 2; }
            sum += chunk[(i + win) % WIDTH] - chunk[i];
        }
        boolean white = max - mean > mean - min;
        int at = (white ? maxAt : minAt) % WIDTH;
        float threshold = (float) ((white ? max : min) + mean) / 2;
        int left = 0, right = 0;
        while (left < WIDTH / 4 && (smooth[Math.floorMod(at - left - 1, WIDTH)] > threshold) == white) left++;
        while (right < WIDTH / 4 && (smooth[(at + right + 1) % WIDTH] > threshold) == white) right++;
        int len = left + right + 1;
        if (len < WIDTH / 50 || len > WIDTH * 12 / 100) return -1;
        int first = at - left;
        double pulse = 0, rest = 0, dev = 0;
        int restN = WIDTH - len - 20;
        for (int i = 0; i < len; i++) pulse += chunk[Math.floorMod(first + i, WIDTH)] / len;
        for (int i = 0; i < restN; i++) rest += chunk[Math.floorMod(first + len + 10 + i, WIDTH)] / restN;
        for (int i = 0; i < restN; i++) dev += Math.abs(chunk[Math.floorMod(first + len + 10 + i, WIDTH)] - rest) / restN;
        if (Math.abs(pulse - rest) < 450 || dev > 150) return -1;
        phaseMid = (float) ((pulse + rest) / 2);
        pulseWhite = white;
        return Math.floorMod(first, WIDTH);  // the line starts where the pulse does
    }

    private void begin(int ioc, boolean manual) {
        picture = new FaxPicture(ioc, manual);
        pictureStart = pixelCount;
        phasingChunks = 0;
        lostLines = 0;
    }

    private void startPicture(int drop) {
        picture.dropHead(drop);
        picture.setOffset(offsetHz);
        pictureStart += drop;
        lostLines = 0;
        state = RECEIVING;
    }

    /** Ends the picture, without its last `trim` samples; too short a one is dropped. */
    private void finish(int trim) { finish(trim, picture.manual ? MIN_LINES_MANUAL : MIN_LINES); }

    private void finish(int trim, int minLines) {
        picture.dropTail(trim);
        if (picture.samples() / WIDTH >= minLines) finished = picture;
        picture = null;
    }

    private void toIdle() {
        state = IDLE;
        picture = null;
        locked = false;
        phaseRun = phaseMiss = 0;
    }
}
