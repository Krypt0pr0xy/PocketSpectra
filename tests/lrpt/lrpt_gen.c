/*
 * Test transmitter for Meteor-M LRPT (link layer only, no picture content):
 * CADUs = sync word 0x1ACFFC1D + VCDU (a continuous stream of 100-byte telemetry packets, APID 70,
 * increasing VCDU counter) with 4x interleaved
 * RS(255,223) parity, CCSDS randomised, convolutionally encoded (K=7, r=1/2), QPSK at 72 ksym/s
 * with root-raised-cosine pulses (alpha 0.6), Doppler sweep and noise, written as unsigned 8-bit
 * I/Q at 250 kS/s exactly like the RTL-SDR delivers it to the app.
 *
 * Uses meteor_decode's own scrambler and convolutional encoder (same conventions as the
 * decoder); the RS parity is computed by solving for zero syndromes with the decoder's
 * field and generator roots.
 *
 * Usage: lrpt_gen <out.u8> <seconds> <EsN0 dB>
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "protocol/cadu.h"
#include "ecc/descramble.h"
#include "ecc/viterbi.h"

#define RS_N 255
#define RS_K 223
#define RS_T 32
static uint8_t alpha_[256], log_[256];

static uint8_t gmul(uint8_t a, uint8_t b) { return (a && b) ? alpha_[(log_[a] + log_[b]) % 255] : 0; }
static uint8_t ginv(uint8_t a) { return alpha_[(255 - log_[a]) % 255]; }

static void gf_init(void) {
	int x = 1;
	for (int i = 0; i < 255; i++) {
		alpha_[i] = x;
		log_[x] = i;
		x <<= 1;
		if (x > 255) x ^= 0x187;
	}
}

/* zero syndromes at alpha^((i+112)*11), i = 0..31, with data[k] the coefficient of x^k */
static void rs_encode(uint8_t *block) {
	static uint8_t A[RS_T][RS_T + 1];
	static int ready = 0;
	static uint8_t z[RS_T];
	if (!ready) {
		for (int i = 0; i < RS_T; i++) z[i] = alpha_[((i + 112) * 11) % 255];
		ready = 1;
	}
	for (int i = 0; i < RS_T; i++) {
		/* syndrome of the data part */
		uint8_t s = 0, p = 1;
		for (int k = 0; k < RS_K; k++) { s ^= gmul(block[k], p); p = gmul(p, z[i]); }
		/* coefficients of the parity unknowns block[223..254] */
		for (int j = 0; j < RS_T; j++) { A[i][j] = p; p = gmul(p, z[i]); }
		A[i][RS_T] = s;
	}
	/* Gaussian elimination over GF(256) */
	for (int c = 0; c < RS_T; c++) {
		int r = c;
		while (!A[r][c]) r++;
		if (r != c) for (int j = 0; j <= RS_T; j++) { uint8_t t = A[r][j]; A[r][j] = A[c][j]; A[c][j] = t; }
		uint8_t inv = ginv(A[c][c]);
		for (int j = 0; j <= RS_T; j++) A[c][j] = gmul(A[c][j], inv);
		for (int r2 = 0; r2 < RS_T; r2++) {
			if (r2 == c || !A[r2][c]) continue;
			uint8_t f = A[r2][c];
			for (int j = 0; j <= RS_T; j++) A[r2][j] ^= gmul(f, A[c][j]);
		}
	}
	for (int j = 0; j < RS_T; j++) block[RS_K + j] = A[j][RS_T];
}

static double rrc(double t, double T, double beta) {
	double x = t / T;
	if (fabs(x) < 1e-9) return 1 - beta + 4 * beta / M_PI;
	if (fabs(fabs(4 * beta * x) - 1) < 1e-9)
		return beta / sqrt(2) * ((1 + 2 / M_PI) * sin(M_PI / (4 * beta)) + (1 - 2 / M_PI) * cos(M_PI / (4 * beta)));
	return (sin(M_PI * x * (1 - beta)) + 4 * beta * x * cos(M_PI * x * (1 + beta))) / (M_PI * x * (1 - (4 * beta * x) * (4 * beta * x)));
}

int main(int argc, char **argv) {
	const double fs = 250000, rs = 72000, beta = 0.6;
	double seconds = atof(argv[2]), esn0 = atof(argv[3]);
	gf_init();
	descramble_init();

	/* ---- bit stream of CADUs */
	int ncadu = (int)(seconds * rs * 2 / 8 / sizeof(Cadu)) + 2;
	size_t nbits = (size_t)ncadu * sizeof(Cadu) * 8;
	uint8_t *bits = malloc(nbits);
	size_t bp = 0;
	for (int f = 0; f < ncadu; f++) {
		Cadu c;
		memset(&c, 0, sizeof c);
		uint8_t *v = (uint8_t *)&c.data;
		v[0] = 0x40 | (0x2B >> 2);           /* version 1, spacecraft id */
		v[1] = ((0x2B & 3) << 6) | 5;        /* VCID 5 */
		v[2] = f >> 16; v[3] = f >> 8; v[4] = f;
		/* packet stream: packet k starts at byte 100*k; the header pointer gives the first packet
		 * header that starts inside this VCDU */
		long start = (long)f * VCDU_DATA_LENGTH;
		int ptr = (int)((start + 99) / 100 * 100 - start);
		c.data.mpdu_hdr[0] = ptr >> 8; c.data.mpdu_hdr[1] = ptr & 0xFF;
		for (int i = 0; i < VCDU_DATA_LENGTH; i++) {
			long pos = start + i, k = pos / 100, o = pos % 100;
			uint8_t b;
			if (o == 0) b = 0x08;                        /* version 0, type 0, secondary header */
			else if (o == 1) b = 70;                     /* APID 70 (telemetry) */
			else if (o == 2) b = 0xC0 | ((k >> 8) & 0x3F);  /* standalone packet, sequence count */
			else if (o == 3) b = k & 0xFF;
			else if (o == 4) b = 0;                      /* length - 1 = 93 */
			else if (o == 5) b = 93;
			else b = (uint8_t)(o * 13 + k);
			c.data.mpdu_data[i] = b;
		}
		/* interleaved RS over the 1020 bytes */
		for (int i = 0; i < 4; i++) {
			uint8_t blk[RS_N];
			for (int j = 0; j < RS_N; j++) blk[j] = v[j * 4 + i];
			rs_encode(blk);
			for (int j = 0; j < RS_N; j++) v[j * 4 + i] = blk[j];
		}
		descramble(&c);  /* XOR with the PN sequence = scrambling */
		uint8_t *raw = (uint8_t *)&c;
		uint32_t sw = SYNCWORD;
		raw[0] = sw >> 24; raw[1] = sw >> 16; raw[2] = sw >> 8; raw[3] = sw;
		for (size_t i = 0; i < sizeof c; i++)
			for (int b = 7; b >= 0; b--) bits[bp++] = raw[i] >> b & 1;
	}

	/* ---- convolutional encoding, 32 bits at a time with the decoder's encoder */
	size_t nsym = nbits;  /* one QPSK symbol per input bit (two coded bits) */
	uint8_t *g1 = malloc(nsym), *g2 = malloc(nsym);
	uint32_t state = 0;
	for (size_t w = 0; w < nbits / 32; w++) {
		uint32_t word = 0;
		for (int b = 0; b < 32; b++) word = word << 1 | bits[w * 32 + b];
		uint64_t out;
		state = conv_encode_u32(&out, state, word);
		for (int b = 31; b >= 0; b--) {
			size_t k = w * 32 + (31 - b);
			g1[k] = out >> (2 * b + 1) & 1;
			g2[k] = out >> (2 * b) & 1;
		}
	}

	/* ---- QPSK + RRC at 250 kS/s, Doppler sweep +2.5 kHz -> -2.5 kHz, noise */
	size_t nout = (size_t)(seconds * fs);
	FILE *o = fopen(argv[1], "wb");
	double T = 1.0 / rs, phase = 0;
	double sigma = sqrt(0.5 / pow(10, esn0 / 10) * fs / rs) * 0.35;  /* Es normalised to the pulse energy */
	srand(42);
	uint8_t *buf = malloc(2 * 65536);
	size_t bi = 0;
	/* leading 0.5 s of noise only, like before the satellite rises */
	size_t lead = (size_t)(0.5 * fs);
	for (size_t n = 0; n < nout + lead; n++) {
		double I = 0, Q = 0;
		if (n >= lead) {
			double t = (n - lead) / fs;
			long k0 = (long)floor(t / T);
			for (long k = k0 - 8; k <= k0 + 8; k++) {
				if (k < 0 || (size_t)k >= nsym) continue;
				double p = rrc(t - k * T, T, beta);
				/* meteor_decode takes the second soft value of a pair as G1 and the first as G2
				 * (see its correlator, which swaps the bit pairs of the encoded sync word) */
				I += (g2[k] ? -1 : 1) * p;
				Q += (g1[k] ? -1 : 1) * p;
			}
			double f = 2500 - 5000 * (n - lead) / (double)nout;
			phase += 2 * M_PI * f / fs;
			double c = cos(phase), s = sin(phase);
			double i2 = I * c - Q * s, q2 = I * s + Q * c;
			I = 0.25 * i2; Q = 0.25 * q2;
		}
		double u1 = (rand() + 1.0) / (RAND_MAX + 2.0), u2 = (rand() + 1.0) / (RAND_MAX + 2.0);
		double r = sqrt(-2 * log(u1)) * sigma;
		I += r * cos(2 * M_PI * u2);
		Q += r * sin(2 * M_PI * u2);
		int vi = (int)lround(127.5 + 127 * I), vq = (int)lround(127.5 + 127 * Q);
		buf[bi++] = vi < 0 ? 0 : vi > 255 ? 255 : vi;
		buf[bi++] = vq < 0 ? 0 : vq > 255 ? 255 : vq;
		if (bi == 2 * 65536) { fwrite(buf, 1, bi, o); bi = 0; }
	}
	fwrite(buf, 1, bi, o);
	fclose(o);
	fprintf(stderr, "%d CADUs, %zu Symbole, %.1f s\n", ncadu, nsym, seconds);
	return 0;
}
