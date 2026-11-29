// Own AIS transmitter: real AIVDM payloads (gpsd examples) -> HDLC (CRC-16 X.25, bit stuffing,
// flags, LSB first per octet) -> NRZI -> GMSK (BT 0.4, 9600 Bd, +-2.4 kHz) on channel A or B,
// with a stick frequency error and noise, as complex samples at 288 kS/s -> AisRx.
// Usage: ais_test <noise sigma> <freq error Hz>
#include "ais_rx.h"
#include <cstdio>
#include <cstring>
#include <random>
#include <string>

static std::vector<uint8_t> armour(const std::string& p, int fill) {
  std::vector<int> bits;
  for (char ch : p) { int v = ch - 48; if (v > 40) v -= 8; for (int i = 5; i >= 0; i--) bits.push_back(v >> i & 1); }
  bits.resize(bits.size() - fill);
  std::vector<uint8_t> out((bits.size() + 7) / 8);
  for (size_t i = 0; i < bits.size(); i++) out[i / 8] |= bits[i] << (7 - i % 8);
  return out;
}

// Pure noise for a long time: no frame may come out (ten slicers find CRC-16 matches in noise
// now and then; only frames carried by a signal above the noise floor count).
static int noiseOnly(double secs) {
  std::mt19937 rng(7); std::normal_distribution<float> nd(0, 0.3f);
  AisRx rx; std::vector<uint8_t> u8(2 * 16384 / 2);
  size_t n = (size_t)(secs * 288000), got = 0;
  for (size_t done = 0; done < n; done += u8.size() / 2) {
    for (auto& v : u8) v = (uint8_t)std::clamp((int)lrint(127.4 + 100 * nd(rng)), 0, 255);
    rx.onSamples(u8.data(), u8.size());
    got += rx.poll().size();
  }
  printf("%.0f s nur Rauschen: %zu Meldungen, CRC-Fehler %ld\n", secs, got, rx.badCrc());
  return got == 0 ? 0 : 1;
}

int main(int argc, char** argv) {
  if (argc > 2 && std::string(argv[1]) == "noise") return noiseOnly(atof(argv[2]));
  double sigma = atof(argv[1]), ferr = atof(argv[2]);
  std::vector<std::vector<uint8_t>> msgs = {
    armour("177KQJ5000G?tO`K>RA1wUbN0TKH", 0),
    armour("55?MbV02;H;s<HtKR20EHE:0@T4@Dn2222222216L961O5Gf0NSQEp6ClRp888888888880", 2),
    armour("B52K>;h00Fc>jpUlNV@ikwpUoP06", 0),  // class B position (type 18)
  };
  const double fs = 288000, rb = 9600, dev = 2400;
  const int sps = 30;  // 288000 / 9600
  // gaussian pulse (BT 0.4) for the frequency, sampled at fs
  const double bt = 0.4; std::vector<double> g; double gs = 0;
  for (int i = -2 * sps; i <= 2 * sps; i++) { double t = i / (double)sps; double a = 2 * M_PI * bt / sqrt(log(2.0));
    double v = 0.5 * (erf(a * (t + 0.5) / sqrt(2.0) / 1) - erf(a * (t - 0.5) / sqrt(2.0) / 1)); g.push_back(v); gs += v; }
  for (auto& v : g) v /= gs / sps;  // area = one bit -> full deviation for a constant run

  std::mt19937 rng(3); std::normal_distribution<float> nd(0, (float)sigma);
  AisRx rx;
  std::vector<cf> sig; double phase = 0;
  int sent = 0; int expect[2] = {0, 0};
  std::vector<std::vector<uint8_t>> sentMsgs;
  for (int pkt = 0; pkt < 24; pkt++) {
    auto& m = msgs[pkt % msgs.size()];
    int ch = (pkt / 3) % 2;
    // HDLC frame bits
    std::vector<uint8_t> fr = m; uint16_t crc = 0xFFFF;
    for (uint8_t v : fr) { crc ^= v; for (int i = 0; i < 8; i++) crc = (crc & 1) ? (crc >> 1) ^ 0x8408 : crc >> 1; }
    crc ^= 0xFFFF; fr.push_back(crc & 0xFF); fr.push_back(crc >> 8);
    std::vector<int> bits;
    for (int i = 0; i < 24; i++) bits.push_back(i & 1);             // training
    auto flag = [&] { for (int i = 0; i < 8; i++) bits.push_back((0x7E >> i) & 1); };
    flag(); int ones = 0;
    for (uint8_t v : fr) for (int i = 0; i < 8; i++) { int b = v >> i & 1; bits.push_back(b);
      if (b) { if (++ones == 5) { bits.push_back(0); ones = 0; } } else ones = 0; }
    flag(); for (int i = 0; i < 8; i++) bits.push_back(0);
    // NRZI + GMSK
    std::vector<double> nrz; int level = 1;
    for (int b : bits) { if (!b) level = -level; nrz.push_back(level); }
    size_t gap = (size_t)(0.15 * fs), len = nrz.size() * sps + g.size();
    std::vector<double> fq(len, 0);
    for (size_t k = 0; k < nrz.size(); k++) for (size_t j = 0; j < g.size(); j++) fq[k * sps + j] += nrz[k] * g[j];
    double off = (ch ? 75000 : 25000) + ferr;
    for (size_t i = 0; i < gap + len; i++) {
      double f = off + (i >= gap ? dev * fq[i - gap] : 0);
      double amp = i >= gap ? 0.5 : 0.0;
      phase += 2 * M_PI * f / fs;
      sig.push_back(cf((float)(amp * cos(phase) + nd(rng)), (float)(amp * sin(phase) + nd(rng))));
    }
    sent++; expect[ch]++; sentMsgs.push_back(m);
  }
  for (int i = 0; i < 30000; i++) sig.push_back(cf(nd(rng), nd(rng)));
  // quantise like the stick (8 bit) and feed in USB-sized blocks
  std::vector<uint8_t> u8(2 * sig.size());
  for (size_t i = 0; i < sig.size(); i++) {
    u8[2 * i] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * sig[i].real()), 0, 255);
    u8[2 * i + 1] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * sig[i].imag()), 0, 255);
  }
  for (size_t i = 0; i < u8.size(); i += 16384) rx.onSamples(u8.data() + i, std::min<size_t>(16384, u8.size() - i));
  auto got = rx.poll();
  int okA = 0, okB = 0, match = 0;
  for (auto& f : got) {
    (f.channel == 'A' ? okA : okB)++;
    for (auto& m : msgs) if (m == f.bytes) { match++; break; }
  }
  printf("gesendet %d (A %d, B %d), empfangen %zu (A %d, B %d), inhaltlich korrekt %d, CRC-Fehler %ld\n",
         sent, expect[0], expect[1], got.size(), okA, okB, match, rx.badCrc());
  // hex dump of the first frame of each type for the Kotlin parser test
  if (argc > 3) for (auto& f : got) { printf("%c ", f.channel); for (auto v : f.bytes) printf("%02x", v); printf("\n"); }
  return match >= sent - 3 ? 0 : 1;
}
