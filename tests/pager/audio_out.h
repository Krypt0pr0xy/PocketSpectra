#pragma once
#include "common.h"
class AudioOut { public:
  std::vector<float> L, R;
  void write(const float* s, size_t f){ for(size_t i=0;i<f;i++){L.push_back(s[2*i]);R.push_back(s[2*i+1]);} }
};
