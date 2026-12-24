cmake_minimum_required(VERSION 3.16)
# Host test: DAB recording -> DabRx (app code) -> welle.io backend. Sources are copied next to stub headers by run_all.sh
project(dabtest C CXX)
set(CMAKE_CXX_STANDARD 17)
add_compile_options(-O2)
set(W ${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/welle.io/src)
file(GLOB FAAD_SRC ${W}/libs/faad2/libfaad/*.c)
set(MPG ${W}/libs/mpg123)
set(L ${MPG}/libmpg123)
add_executable(dabtest ${STAGE}/main.cpp ${STAGE}/dab_rx.cpp
  ${W}/backend/dab-audio.cpp ${W}/backend/decoder_adapter.cpp ${W}/backend/dab_decoder.cpp
  ${W}/backend/dabplus_decoder.cpp ${W}/backend/charsets.cpp ${W}/backend/dab-constants.cpp
  ${W}/backend/mot_manager.cpp ${W}/backend/pad_decoder.cpp ${W}/backend/eep-protection.cpp
  ${W}/backend/fib-processor.cpp ${W}/backend/fic-handler.cpp ${W}/backend/msc-handler.cpp
  ${W}/backend/freq-interleaver.cpp ${W}/backend/ofdm-decoder.cpp ${W}/backend/ofdm-processor.cpp
  ${W}/backend/phasereference.cpp ${W}/backend/phasetable.cpp ${W}/backend/tii-decoder.cpp
  ${W}/backend/protTables.cpp ${W}/backend/radio-receiver.cpp ${W}/backend/tools.cpp
  ${W}/backend/uep-protection.cpp ${W}/backend/viterbi.cpp
  ${W}/various/Xtan2.cpp ${W}/various/channels.cpp ${W}/various/fft.cpp ${W}/various/profiling.cpp ${W}/various/wavfile.c
  ${W}/libs/fec/decode_rs_char.c ${W}/libs/fec/encode_rs_char.c ${W}/libs/fec/init_rs_char.c
  ${W}/libs/kiss_fft/kiss_fft.c
  ${MPG}/compat/compat.c ${MPG}/compat/compat_str.c ${L}/parse.c ${L}/frame.c ${L}/format.c ${L}/dct64.c
  ${L}/equalizer.c ${L}/id3.c ${L}/icy.c ${L}/icy2utf8.c ${L}/optimize.c ${L}/readers.c ${L}/tabinit.c
  ${L}/libmpg123.c ${L}/lfs_wrap.c ${L}/index.c ${L}/layer1.c ${L}/layer2.c ${L}/layer3.c ${L}/dither.c
  ${L}/feature.c ${L}/synth.c ${L}/synth_real.c ${L}/ntom.c ${L}/synth_8bit.c ${L}/synth_s32.c
  ${L}/stringbuf.c ${FAAD_SRC})
target_include_directories(dabtest PRIVATE ${STAGE} ${W} ${W}/backend ${W}/various ${W}/input ${W}/libs/fec ${W}/libs/kiss_fft ${W}/libs/mpg123 ${W}/libs/mpg123/include ${W}/libs/faad2 ${W}/libs/faad2/include ${W}/libs/faad2/libfaad ${W}/libs/faad2/libfaad/codebook)
target_compile_definitions(dabtest PRIVATE KISSFFT DABLIN_AAC_FAAD2 OPT_GENERIC HAVE_CONFIG_H)
target_compile_options(dabtest PRIVATE -w)
target_link_libraries(dabtest pthread)
