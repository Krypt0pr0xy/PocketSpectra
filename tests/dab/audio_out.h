#pragma once
#include "common.h"
class AudioOut { public:
  std::atomic<size_t> frames{0}; int rate_=0; double sumsq=0;
  bool start(int r){ rate_=r; return true; } int sampleRate() const { return rate_; }
  void flush(){}
  void writeS16(const int16_t* s, size_t f){ for(size_t i=0;i<2*f;i++) sumsq+=double(s[i])*s[i]; frames+=f; }
};
