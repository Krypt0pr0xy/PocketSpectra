// mbelib host test (the AMBE+2 speech synthesis of DMR and dPMR, third_party/mbelib, local patch in
// docs/THIRD_PARTY.md): two frames in a row with the lowest pitch (b0 = 119, L = 56 harmonics).
// The spectral amplitudes of the frame before are interpolated at l * L(prev) / L(cur); for l = L
// that is index 56 with weight 0 for the next one, index 57, which is past the end of log2Ml[57].
// In the struct the next float is PHIl[0]: set to NaN here, the result must stay finite. Built
// with AddressSanitizer and UndefinedBehaviorSanitizer by run_all.sh.
#include <cmath>
#include <cstdio>
#include <cstring>
extern "C" {
#include "mbelib.h"
}

int main() {
    int fails = 0;
    mbe_parms cur, prev, enh;
    mbe_initMbeParms(&cur, &prev, &enh);
    char d[49];
    memset(d, 0, sizeof d);
    // b0 = 119 = 1110111: bits 0..3 and 37..39 of the 49 data bits
    const int b0[7] = {1, 1, 1, 0, 1, 1, 1};
    for (int i = 0; i < 4; i++) d[i] = (char)b0[i];
    for (int i = 0; i < 3; i++) d[37 + i] = (char)b0[4 + i];
    prev.L = 56;
    for (int l = 0; l < 57; l++) prev.log2Ml[l] = 1.f;
    prev.PHIl[0] = NAN;  // the float after log2Ml[56]
    int r = mbe_decodeAmbe2450Parms(d, &cur, &prev);
    bool finite = true;
    for (int l = 1; l <= cur.L; l++) finite &= std::isfinite(cur.log2Ml[l]) && std::isfinite(cur.Ml[l]);
    bool ok = r == 0 && cur.L == 56 && finite;
    printf("   %s lowest pitch twice: L = %d, spectral amplitudes %s\n", ok ? "OK  " : "FAIL", cur.L, finite ? "finite" : "not finite (read past log2Ml)");
    fails += !ok;
    printf(fails ? "MBELIB TEST FAILED (%d)\n" : "mbelib: all checks passed\n", fails);
    return fails ? 1 : 0;
}
