/*
 * All of RNNoise (https://github.com/xiph/rnnoise, v0.1.1, BSD license: see COPYING) 
 * as one source file. The files next to this one are as they were released, without 
 * the training tools. Later versions are too slow for a small Raspberry Pi: on a Pi 
 * Zero 2 W this one takes 15% of a core and the next one, with its small model, 136%.
 *
 * Its functions are renamed since some have the names of those in libopus, which is
 * linked statically on Windows.
 */
#define common amp_rnn_common
#define compute_rnn amp_rnn_compute_rnn
#define rnn_autocorr amp_rnn_rnn_autocorr
#define rnn_fft_alloc amp_rnn_rnn_fft_alloc
#define rnn_fft_alloc_arch_c amp_rnn_rnn_fft_alloc_arch_c
#define rnn_fft_alloc_twiddles amp_rnn_rnn_fft_alloc_twiddles
#define rnn_fft_c amp_rnn_rnn_fft_c
#define rnn_fft_free amp_rnn_rnn_fft_free
#define rnn_fft_free_arch_c amp_rnn_rnn_fft_free_arch_c
#define rnn_fft_impl amp_rnn_rnn_fft_impl
#define rnn_ifft_c amp_rnn_rnn_ifft_c
#define rnn_lpc amp_rnn_rnn_lpc
#define rnn_pitch_downsample amp_rnn_rnn_pitch_downsample
#define rnn_pitch_search amp_rnn_rnn_pitch_search
#define rnn_pitch_xcorr amp_rnn_rnn_pitch_xcorr
#define rnn_remove_doubling amp_rnn_rnn_remove_doubling
#define rnnoise_create amp_rnn_rnnoise_create
#define rnnoise_destroy amp_rnn_rnnoise_destroy
#define rnnoise_get_frame_size amp_rnn_rnnoise_get_frame_size
#define rnnoise_get_size amp_rnn_rnnoise_get_size
#define rnnoise_init amp_rnn_rnnoise_init
#define rnnoise_model_free amp_rnn_rnnoise_model_free
#define rnnoise_model_from_file amp_rnn_rnnoise_model_from_file
#define rnnoise_model_orig amp_rnn_rnnoise_model_orig
#define rnnoise_process_frame amp_rnn_rnnoise_process_frame

#include "celt_lpc.c"
#include "kiss_fft.c"
#include "pitch.c"
#include "rnn.c"
#include "rnn_data.c"
#include "rnn_reader.c"
#include "denoise.c"
