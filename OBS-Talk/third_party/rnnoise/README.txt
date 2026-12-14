RNNoise 0.1.1 (https://github.com/xiph/rnnoise, tag v0.1.1, commit 6cbfd53eb348a8d394e0757b4025c6ded34eb2b6).
BSD 3-clause license, see COPYING. Only the files needed for rnnoise_create/rnnoise_process_frame with the
built-in model are included (src/*.c minus rnn_reader.c, and include/rnnoise.h). The only change: the variable-length
arrays in celt_lpc.c and pitch.c are allocated with _alloca, because MSVC does not support them in C.
Used by NoiseReduction.cpp.
