#pragma once
// Audio stub for the long-run test: counts frames and watches for invalid samples instead of
// storing them (10 minutes of stereo would be hundreds of MB).
#include "common.h"
#include <cmath>
class WavRecorder;
class AudioOut { public:
  size_t frames = 0, bad = 0; double sumsq = 0;
  void write(const float* s, size_t f){ for(size_t i=0;i<2*f;i++){ if(!std::isfinite(s[i])||std::fabs(s[i])>8.f) bad++; sumsq+=s[i]*s[i]; } frames+=f; }
};
