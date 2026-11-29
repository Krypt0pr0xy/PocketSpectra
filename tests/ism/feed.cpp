// Feeds cu8 recordings (with 1 s of silence between them) through the app's FifoWriter into the
// FIFO rtl_433 reads, at about real time, and reports dropped bytes.
#include "fifo_writer.h"
#include <fstream>
#include <thread>
const U8Lut kU8;
int main(int argc,char**argv){
  FifoWriter ism; ism.setPath(argv[1]);
  std::vector<uint8_t> all, gap(250000*2*1, 127);  // 1 s of silence between files
  for(int i=2;i<argc;i++){ std::ifstream f(argv[i],std::ios::binary); std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)),{}); all.insert(all.end(),gap.begin(),gap.end()); all.insert(all.end(),d.begin(),d.end()); }
  all.insert(all.end(),gap.begin(),gap.end());
  for(size_t p=0;p<all.size();p+=16384){ ism.write(all.data()+p,std::min<size_t>(16384,all.size()-p)); std::this_thread::sleep_for(std::chrono::microseconds(16384LL*1000000/500000/4)); }
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  fprintf(stderr,"dropped=%llu\n",(unsigned long long)ism.dropped());
  ism.close();
}
