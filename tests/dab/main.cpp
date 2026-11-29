// DAB host test: plays a recorded ensemble (cu8 at 2.048 MS/s) through the app's DabRx (welle.io)
// in about real time starts the first service and prints the state, audio and slideshow statistics.
#include "dab_rx.h"
#include <cstdio>
#include <cmath>
#include <algorithm>
#include <fstream>
#include <thread>
const U8Lut kU8;
int main(int argc,char**argv){
  std::ifstream f(argv[1],std::ios::binary); std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)),{});
  // optional frequency shift (Hz) of the whole recording: checks the frequency correction that
  // the stick calibration takes from welle.io
  double shift = argc>2 ? atof(argv[2]) : 0;
  if(shift!=0){ double w=2*M_PI*shift/2048000.0;
    for(size_t i=0;i+1<d.size();i+=2){ double ph=w*(i/2); double I=d[i]-127.5, Q=d[i+1]-127.5, c=cos(ph), s=sin(ph);
      d[i]=(uint8_t)std::clamp((int)lrint(127.5+I*c-Q*s),0,255); d[i+1]=(uint8_t)std::clamp((int)lrint(127.5+I*s+Q*c),0,255); } }
  AudioOut ao; DabRx rx(ao); rx.restart(false);
  size_t pos=0, chunk=65536; bool playing=false; uint32_t sid=0;
  auto t0=std::chrono::steady_clock::now();
  while(pos<d.size()){
    // feed at ~real time (2.048 MS/s = 4.096 MB/s)
    rx.onSamples(d.data()+pos,std::min(chunk,d.size()-pos)); pos+=chunk;
    double el=std::chrono::duration<double>(std::chrono::steady_clock::now()-t0).count();
    double ahead=pos/4096000.0-el; if(ahead>0) std::this_thread::sleep_for(std::chrono::duration<double>(ahead));
    if(!playing && pos%(chunk*16)==0){
      std::string s=rx.stateJson(); auto p=s.find("\"sid\":");
      if(p!=std::string::npos){ sid=std::stoul(s.substr(p+6)); playing=rx.play(sid); printf("t=%.1fs play sid=%u -> %d\n",pos/4096000.0,sid,playing); }
    }
  }
  std::this_thread::sleep_for(std::chrono::seconds(1));
  printf("STATE %s\n", rx.stateJson().c_str());
  printf("audio frames=%zu rate=%d (%.2f s), rms=%.0f\n", ao.frames.load(), ao.rate_, ao.rate_? double(ao.frames)/ao.rate_:0, ao.frames? sqrt(ao.sumsq/(2*ao.frames)):0);
  int id; auto sl=rx.slide(&id); printf("slides=%d bytes=%zu\n",id,sl.size());
  rx.shutdown();
}
