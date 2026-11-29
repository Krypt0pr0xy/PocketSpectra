// Own ACARS transmitter (ARINC 618 framing: pre-key, '+*', SYN SYN SOH, 7 bit + odd parity,
// ETX, CRC-16, DEL) as MSK 2400 bit/s (1200/2400 Hz) on VHF AM, two channels, both tone
// conventions, bit rate error and noise, as RTL-SDR cu8 at 960 kS/s -> AcarsRx.
// Usage: acars_test <noise sigma> <convention 0|1> <bit rate error ppm>
#include "acars_rx.h"
#include <cstdio>
#include <cstring>
#include <random>
#include <string>

static uint8_t par(uint8_t c) { return (__builtin_popcount(c) & 1) ? c : (c | 0x80); }
static uint16_t crcUp(uint16_t crc, uint8_t b) { crc ^= b; for (int i = 0; i < 8; i++) crc = (crc & 1) ? (crc >> 1) ^ 0x8408 : crc >> 1; return crc; }

static std::vector<uint8_t> frame(const std::string& body) {
  std::vector<uint8_t> f;
  for (int i = 0; i < 16; i++) f.push_back(0xFF);           // pre-key: all ones
  f.push_back(par('+')); f.push_back(par('*'));
  f.push_back(0x16); f.push_back(0x16); f.push_back(0x01);   // SYN SYN SOH
  std::vector<uint8_t> raw;
  for (char ch : body) raw.push_back(par((uint8_t)ch));
  raw.push_back(0x83);                                        // ETX with parity
  uint16_t crc = 0; for (auto v : raw) crc = crcUp(crc, v);
  f.insert(f.end(), raw.begin(), raw.end());
  f.push_back(crc & 0xFF); f.push_back(crc >> 8);
  f.push_back(0x7F); f.push_back(0x7F);
  return f;
}

int main(int argc, char** argv) {
  double sigma = atof(argv[1]); int conv = atoi(argv[2]); double ppm = atof(argv[3]);
  std::vector<std::string> bodies = {
    std::string("2.D-AICI") + "\x15" + "H11" + "\x02" + "M01ACFG5XU#CFBTEST SIGNAL POCKET SPECTRA",
    std::string("2.D-ABYT") + "\x15" + "5Z2" + "\x02" + "M02ALH1234/B1 FRA ZRH ETA 1432",
    std::string("2.HB-JVC") + "\x15" + "_d3",                  // no text (link test)
  };
  const double fs = 960000, rb = 2400 * (1 + ppm * 1e-6);
  const int64_t center = 131675000;
  const int64_t chans[2] = {131525000, 131725000};
  std::mt19937 rng(5); std::normal_distribution<float> nd(0, (float)sigma);
  std::vector<cf> sig;
  int sent = 0;
  std::vector<std::string> sentBodies;
  for (int pkt = 0; pkt < 12; pkt++) {
    std::string body = bodies[pkt % bodies.size()];
    if (body.find('\x02') != std::string::npos) body += " #" + std::to_string(pkt);
    sentBodies.push_back(body);
    auto fr = frame(body);
    std::vector<int> bits; for (auto v : fr) for (int i = 0; i < 8; i++) bits.push_back(v >> i & 1);
    double off = (double)(chans[pkt % 2] - center) + 300;   // + carrier offset
    // silence, then carrier with the MSK audio
    size_t gap = (size_t)(0.1 * fs), len = (size_t)(bits.size() / rb * fs) + 2000;
    double ph = 0, aph = 0; int prev = 0;
    for (size_t i = 0; i < gap + len; i++) {
      double a = 0;
      if (i >= gap) {
        size_t k = (size_t)((i - gap) / fs * rb);
        int tone = 0;
        if (k < bits.size()) { int b = bits[k]; int pb = k ? bits[k - 1] : prev; tone = b ^ pb ^ conv; }
        aph += 2 * M_PI * (tone ? 2400.0 : 1200.0) / fs;
        a = 0.4 * (1 + 0.6 * sin(aph));
      }
      ph += 2 * M_PI * off / fs;
      sig.push_back(cf((float)(a * cos(ph) + nd(rng)), (float)(a * sin(ph) + nd(rng))));
    }
    sent++;
  }
  for (int i = 0; i < 20000; i++) sig.push_back(cf(nd(rng), nd(rng)));
  std::vector<uint8_t> u8(2 * sig.size());
  for (size_t i = 0; i < sig.size(); i++) {
    u8[2 * i] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * sig[i].real()), 0, 255);
    u8[2 * i + 1] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * sig[i].imag()), 0, 255);
  }
  AcarsRx rx;
  for (size_t i = 0; i < u8.size(); i += 65536) rx.onSamples(u8.data() + i, std::min<size_t>(65536, u8.size() - i));
  auto got = rx.poll();
  int ok = 0;
  for (auto& m : got) {
    std::string s(m.bytes.begin(), m.bytes.end());
    for (auto& b : sentBodies) if (s == b) { ok++; break; }
  }
  printf("gesendet %d (davon %d gleiche Linktests), empfangen %zu, korrekt %d, CRC-Fehler %ld\n", sent, 2, got.size(), ok, rx.badCrc());
  if (argc > 4) for (auto& m : got) { std::string s(m.bytes.begin(), m.bytes.end()); for (auto& c : s) if (c < 32) c = '|'; printf("  %.3f MHz: %s\n", m.freq / 1e6, s.c_str()); }
  return ok >= sent - 3 ? 0 : 1;
}
