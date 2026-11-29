// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.apt;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * NOAA APT (Automatic Picture Transmission) decoder.
 *
 * Input: FM-demodulated audio at any sample rate (live from the receiver or from a WAV file).
 * The 2400 Hz subcarrier is AM-demodulated, resampled to 4160 words/s and cut into lines of
 * 2080 words using the 1040 Hz sync A pattern at the start of each line:
 *
 *   sync A 39 | space A 47 | image A 909 | telemetry A 45 | sync B 39 | space B 47 | image B 909 | telemetry B 45
 *
 * Pure Java (no Android classes) so it can be tested on a PC.
 */
public final class AptDecoder {
    public static final int WORD_RATE = 4160;
    public static final int LINE = 2080;
    public static final int MAX_LINES = 4800;  // 2 lines/s
    public static final int IMAGE_A = 39 + 47;            // first pixel of image A
    public static final int IMAGE_B = 1040 + 39 + 47;     // first pixel of image B
    public static final int IMAGE_WIDTH = 909;

    private static final int SYNC_LEN = 39;
    private static final float[] SYNC_A = syncTemplate();

    private final double fs;
    // AM demodulation: mix 2400 Hz to DC, lowpass I/Q, magnitude
    private final double carrierStep;
    private double carrierPhase;
    private final float[] lp;
    private final float[] histI, histQ;
    private int histPos;
    // resampler to the word rate
    private final double wordStep;
    private double wordPhase;
    private float prevEnv;
    // word stream and line assembly
    private float[] words = new float[LINE * 4];
    private int wordCount;              // valid words in `words`
    private int lineStart = -1;         // start of the next line in `words` (when locked)
    private int missed;
    private final List<float[]> lines = new ArrayList<>();
    private float lastSyncQuality;

    public AptDecoder(double sampleRate) {
        fs = sampleRate;
        carrierStep = 2 * Math.PI * 2400.0 / fs;
        // windowed-sinc lowpass, cutoff 2.1 kHz (APT video bandwidth ~2 kHz)
        int n = (int) Math.round(fs / 2100.0 * 4) | 1;
        lp = new float[n];
        double sum = 0;
        for (int i = 0; i < n; i++) {
            double x = i - (n - 1) / 2.0;
            double fc = 2100.0 / fs;
            double sinc = x == 0 ? 2 * fc : Math.sin(2 * Math.PI * fc * x) / (Math.PI * x);
            double w = 0.42 - 0.5 * Math.cos(2 * Math.PI * i / (n - 1)) + 0.08 * Math.cos(4 * Math.PI * i / (n - 1));
            lp[i] = (float) (sinc * w);
            sum += lp[i];
        }
        for (int i = 0; i < n; i++) lp[i] /= sum;
        histI = new float[n];
        histQ = new float[n];
        wordStep = WORD_RATE / fs;
    }

    /** Sync A: 4 words black, 7 cycles of 1040 Hz (2 white, 2 black words), 7 words black; zero mean. */
    private static float[] syncTemplate() {
        float[] t = new float[SYNC_LEN];
        for (int i = 0; i < 7; i++) {
            t[4 + i * 4] = 1;
            t[4 + i * 4 + 1] = 1;
        }
        float mean = 0;
        for (float v : t) mean += v;
        mean /= t.length;
        float norm = 0;
        for (int i = 0; i < t.length; i++) {
            t[i] -= mean;
            norm += t[i] * t[i];
        }
        norm = (float) Math.sqrt(norm);
        for (int i = 0; i < t.length; i++) t[i] /= norm;
        return t;
    }

    /** Feeds audio samples; returns the number of new complete lines. */
    public int process(float[] audio, int offset, int count) {
        int before = lines.size();
        int n = lp.length;
        for (int k = 0; k < count; k++) {
            float x = audio[offset + k];
            carrierPhase += carrierStep;
            if (carrierPhase > 2 * Math.PI) carrierPhase -= 2 * Math.PI;
            histI[histPos] = (float) (x * Math.cos(carrierPhase));
            histQ[histPos] = (float) (-x * Math.sin(carrierPhase));
            histPos = (histPos + 1) % n;
            float i = 0, q = 0;
            int p = histPos;
            for (int j = 0; j < n; j++) {
                i += lp[j] * histI[p];
                q += lp[j] * histQ[p];
                p = (p + 1) % n;
            }
            float env = (float) (2 * Math.sqrt(i * i + q * q));
            wordPhase += wordStep;
            while (wordPhase >= 1.0) {
                wordPhase -= 1.0;
                // the word instant lies between the previous sample and this one
                float frac = (float) (1.0 - wordPhase / wordStep);
                frac = Math.max(0, Math.min(1, frac));
                pushWord(prevEnv + (env - prevEnv) * frac);
            }
            prevEnv = env;
        }
        return lines.size() - before;
    }

    private void pushWord(float w) {
        if (wordCount == words.length) {
            // drop consumed words at the front
            int keep = lineStart >= 0 ? lineStart : wordCount - 2 * LINE - SYNC_LEN;
            keep = Math.max(0, Math.min(keep, wordCount));
            System.arraycopy(words, keep, words, 0, wordCount - keep);
            wordCount -= keep;
            if (lineStart >= 0) lineStart -= keep;
        }
        words[wordCount++] = w;
        if (lineStart < 0) {
            if (wordCount >= 2 * LINE + SYNC_LEN) acquire();
        } else if (wordCount >= lineStart + LINE + SYNC_LEN + 8) {
            emitLine();
        }
    }

    /** Normalised correlation with the sync A pattern at word position p (-1..1). */
    private float sync(int p) {
        float mean = 0;
        for (int k = 0; k < SYNC_LEN; k++) mean += words[p + k];
        mean /= SYNC_LEN;
        float c = 0, e = 0;
        for (int k = 0; k < SYNC_LEN; k++) {
            float v = words[p + k] - mean;
            c += SYNC_A[k] * v;
            e += v * v;
        }
        return e > 1e-12f ? c / (float) Math.sqrt(e) : 0;
    }

    /**
     * Not locked yet: find a sync that repeats exactly one line later. A single match is not
     * enough, normalised correlation also "finds" patterns in faint noise (e.g. before the pass).
     */
    private void acquire() {
        int start = wordCount - 2 * LINE - SYNC_LEN;
        int best = -1;
        float bestC = 0.55f;  // minimum quality of both syncs
        for (int p = start; p < start + LINE; p++) {
            float c = Math.min(sync(p), sync(p + LINE));
            if (c > bestC) { bestC = c; best = p; }
        }
        if (best >= 0) {
            lineStart = best;
            missed = 0;
        } else {
            // keep the buffer from growing: discard the oldest words
            int drop = LINE / 2;
            System.arraycopy(words, drop, words, 0, wordCount - drop);
            wordCount -= drop;
        }
    }

    /** Locked: take one line, then look for the next sync near the expected position. */
    private void emitLine() {
        // at most MAX_LINES (40 min, longer than any pass): a reception left running must not
        // fill the memory; the image then is the last 40 minutes
        if (lines.size() >= MAX_LINES) lines.remove(0);
        lines.add(Arrays.copyOfRange(words, lineStart, lineStart + LINE));
        int expect = lineStart + LINE;
        int best = expect;
        float bestC = -1;
        for (int p = expect - 8; p <= expect + 8; p++) {
            float c = sync(p);
            if (c > bestC) { bestC = c; best = p; }
        }
        lastSyncQuality = bestC;
        if (bestC > 0.35f) {
            lineStart = best;
            missed = 0;
        } else {
            lineStart = expect;        // flywheel through noise
            if (++missed > 20) lineStart = -1;  // lost (or wrong lock): search again
        }
    }

    public int lineCount() { return lines.size(); }

    public float syncQuality() { return lastSyncQuality; }

    /** Raw line (2080 words, linear envelope). */
    public float[] line(int i) { return lines.get(i); }

    /**
     * Grey image as ARGB pixels (2080 x lineCount). Levels are stretched between the 1st and
     * 99th percentile of the whole picture. [flip] rotates by 180 degrees (northbound passes).
     */
    public int[] render(boolean flip) {
        int h = lines.size();
        int[] out = new int[LINE * h];
        if (h == 0) return out;
        float[] sample = new float[Math.min(h, 400) * 64];
        int s = 0;
        for (int i = 0; i < h && s < sample.length; i += Math.max(1, h / 400)) {
            float[] l = lines.get(i);
            for (int j = 0; j < 64 && s < sample.length; j++) sample[s++] = l[IMAGE_A + j * 28 % (LINE - IMAGE_A)];
        }
        float[] sorted = Arrays.copyOf(sample, s);
        Arrays.sort(sorted);
        float lo = sorted[(int) (s * 0.01)];
        float hi = sorted[Math.min(s - 1, (int) (s * 0.99))];
        float scale = hi > lo ? 255f / (hi - lo) : 1f;
        for (int y = 0; y < h; y++) {
            float[] l = lines.get(flip ? h - 1 - y : y);
            for (int x = 0; x < LINE; x++) {
                float v = l[flip ? LINE - 1 - x : x];
                int g = Math.max(0, Math.min(255, Math.round((v - lo) * scale)));
                out[y * LINE + x] = 0xFF000000 | (g << 16) | (g << 8) | g;
            }
        }
        return out;
    }
}
