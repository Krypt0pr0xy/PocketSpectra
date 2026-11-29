// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.apt;

import java.io.DataInputStream;
import java.io.IOException;
import java.io.InputStream;

/**
 * Minimal streaming WAV reader for audio recordings (PCM 8/16/24/32 bit or float, mono/stereo;
 * stereo is mixed to mono). Pure Java.
 */
public final class WavReader implements AutoCloseable {
    private final DataInputStream in;
    public final int sampleRate;
    public final int channels;
    public final int bits;
    public final boolean floatFormat;
    private long remaining;  // bytes of sample data left

    public WavReader(InputStream stream) throws IOException {
        in = new DataInputStream(new java.io.BufferedInputStream(stream, 1 << 16));
        if (!tag().equals("RIFF")) throw new IOException("keine WAV-Datei");
        le32();
        if (!tag().equals("WAVE")) throw new IOException("keine WAV-Datei");
        int rate = 0, ch = 0, b = 0, fmt = 0;
        while (true) {
            String id = tag();
            long size = le32() & 0xFFFFFFFFL;
            if (id.equals("fmt ")) {
                fmt = le16();
                ch = le16();
                rate = le32();
                le32();
                le16();
                b = le16();
                skip(size - 16);
                if (fmt == 0xFFFE && size >= 40) fmt = 1;  // extensible: assume PCM/float by bits
            } else if (id.equals("data")) {
                remaining = size == 0xFFFFFFFFL || size == 0 ? Long.MAX_VALUE : size;
                break;
            } else {
                skip(size + (size & 1));
            }
        }
        if (rate <= 0 || ch <= 0) throw new IOException("WAV-Kopf unvollständig");
        // a damaged or crafted header (billions of samples per second) would make the decoder
        // build a filter of millions of taps; nothing real is above the stick's 3.2 MS/s
        if (rate > 3_200_000 || ch > 8) throw new IOException("WAV-Abtastrate oder Kanalzahl unplausibel");
        sampleRate = rate;
        channels = ch;
        bits = b;
        floatFormat = fmt == 3;
    }

    /** True for an IQ (baseband) recording of an SDR rather than demodulated audio. */
    public boolean looksLikeIq() { return channels == 2 && sampleRate > 96000; }

    /** Reads up to out.length mono samples (-1..1); returns the count, 0 at the end. */
    public int read(float[] out) throws IOException {
        int bytesPer = bits / 8;
        int n = 0;
        try {
            while (n < out.length && remaining >= (long) bytesPer * channels) {
                float acc = 0;
                for (int c = 0; c < channels; c++) acc += sample(bytesPer);
                out[n++] = acc / channels;
                remaining -= (long) bytesPer * channels;
            }
        } catch (java.io.EOFException e) {
            remaining = 0;
        }
        return n;
    }

    private float sample(int bytes) throws IOException {
        switch (bytes) {
            case 1: return (in.readUnsignedByte() - 128) / 128f;
            case 2: return (short) le16() / 32768f;
            case 3: {
                int v = in.readUnsignedByte() | (in.readUnsignedByte() << 8) | (in.readByte() << 16);
                return v / 8388608f;
            }
            case 4: {
                int v = le32();
                return floatFormat ? Float.intBitsToFloat(v) : v / 2147483648f;
            }
            default: throw new IOException("Format nicht unterstützt (" + bits + " Bit)");
        }
    }

    private String tag() throws IOException {
        byte[] b = new byte[4];
        in.readFully(b);
        return new String(b, "US-ASCII");
    }

    private int le16() throws IOException {
        return in.readUnsignedByte() | (in.readUnsignedByte() << 8);
    }

    private int le32() throws IOException {
        return in.readUnsignedByte() | (in.readUnsignedByte() << 8) | (in.readUnsignedByte() << 16) | (in.readUnsignedByte() << 24);
    }

    private void skip(long n) throws IOException {
        while (n > 0) {
            long s = in.skip(n);
            if (s <= 0) {
                in.readByte();
                s = 1;
            }
            n -= s;
        }
    }

    @Override
    public void close() throws IOException { in.close(); }
}
