# =============================================================================
# Voice isolation and keyword spotting libraries (v0.3.0, DECISIONS D25/D26).
#
#   vc_rnnoise        RNNoise 0.1.1 (Xiph, BSD-3-Clause): a small recurrent
#                     neural network that separates speech from noise. Model
#                     weights are compiled in (rnn_data.c), no files at run time.
#   vc_pocketsphinx   PocketSphinx 5.0.4 (CMU, BSD-2-Clause): offline speech
#                     recognition, used in keyword-spotting mode. The US English
#                     acoustic model + dictionary are zipped at configure time
#                     (speech-en-us.zip, ~5 MB) and embedded in the app.
#
# Both are pinned to an exact commit archive verified by SHA-256 (the same rule
# as JUCE and Signalsmith). Their own build systems are not used: the sources
# are compiled here into static libraries, with RNNoise's C99 variable-length
# arrays patched to fixed sizes (MSVC has no VLAs). Warnings are off for them
# (third-party code), and sanitizers are off for PocketSphinx (its fixed-point
# helpers rely on implementation-defined shifts that UBSan reports).
# =============================================================================

FetchContent_Declare(rnnoise
  URL      https://github.com/xiph/rnnoise/archive/6cbfd53eb348a8d394e0757b4025c6ded34eb2b6.tar.gz
  URL_HASH SHA256=5900832175a507e1ee5d4d596ff2c2b3a4eb66c59d2a12d33095c79e673e953d
  SOURCE_SUBDIR vc-populate-only
)
FetchContent_Declare(pocketsphinx
  URL      https://github.com/cmusphinx/pocketsphinx/archive/a9ec4b881de75771d8e6b8ded2823266589cbd5d.tar.gz
  URL_HASH SHA256=2b05598bcd327782c6e316a0ca09f64b2bb6511845902e9b03dadc22e033b8a0
  SOURCE_SUBDIR vc-populate-only
)
FetchContent_MakeAvailable(rnnoise pocketsphinx)

function(vc_third_party_quiet target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W0)
    target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
  else()
    target_compile_options(${target} PRIVATE -w)
  endif()
endfunction()

# --- RNNoise -------------------------------------------------------------------
set(_rn "${rnnoise_SOURCE_DIR}/src")
set(_rn_patched "${CMAKE_CURRENT_BINARY_DIR}/rnnoise-patched")
file(MAKE_DIRECTORY "${_rn_patched}")
# VLA -> fixed array. Sizes: the largest the library ever asks for
# (PITCH_BUF_SIZE 1728 halved, PITCH_FRAME_SIZE 960, PITCH_MAX_PERIOD 768).
function(vc_rn_patch file from to)
  set(_dst "${_rn_patched}/${file}")
  if(EXISTS "${_dst}.work")
    file(READ "${_dst}.work" _content)
  else()
    file(READ "${_rn}/${file}" _content)
  endif()
  string(FIND "${_content}" "${from}" _at)
  if(_at EQUAL -1)
    message(FATAL_ERROR "RNNoise patch target not found in ${file}: ${from}")
  endif()
  string(REPLACE "${from}" "${to}" _content "${_content}")
  file(WRITE "${_dst}.work" "${_content}")
endfunction()
file(REMOVE "${_rn_patched}/celt_lpc.c.work" "${_rn_patched}/pitch.c.work")
vc_rn_patch(celt_lpc.c "opus_val16 xx[n]" "opus_val16 xx[2048]")
vc_rn_patch(pitch.c "opus_val16 x_lp4[len>>2]" "opus_val16 x_lp4[1024]")
vc_rn_patch(pitch.c "opus_val16 y_lp4[lag>>2]" "opus_val16 y_lp4[1024]")
vc_rn_patch(pitch.c "opus_val32 xcorr[max_pitch>>1]" "opus_val32 xcorr[1024]")
vc_rn_patch(pitch.c "opus_val32 yy_lookup[maxperiod+1]" "opus_val32 yy_lookup[1024]")
foreach(_file celt_lpc.c pitch.c)
  configure_file("${_rn_patched}/${_file}.work" "${_rn_patched}/${_file}" COPYONLY)
endforeach()

# Non-allocating reset for the audio thread (rnnoise_init callocs and would
# leak the old GRU state): appended to a copy of denoise.c.
file(READ "${_rn}/denoise.c" _content)
string(APPEND _content "
/* Added by VoiceChanger: real-time-safe reset, no allocation. */
void rnnoise_vc_reset(DenoiseState *st) {
  RNNState keep = st->rnn;
  memset(st, 0, sizeof(*st));
  st->rnn = keep;
  memset(keep.vad_gru_state, 0, sizeof(float) * keep.model->vad_gru_size);
  memset(keep.noise_gru_state, 0, sizeof(float) * keep.model->noise_gru_size);
  memset(keep.denoise_gru_state, 0, sizeof(float) * keep.model->denoise_gru_size);
}
")
file(WRITE "${_rn_patched}/denoise.c.tmp" "${_content}")
configure_file("${_rn_patched}/denoise.c.tmp" "${_rn_patched}/denoise.c" COPYONLY)

add_library(vc_rnnoise STATIC
  "${_rn_patched}/denoise.c"
  "${_rn}/rnn.c"
  "${_rn}/rnn_data.c"
  "${_rn}/kiss_fft.c"
  "${_rn_patched}/celt_lpc.c"
  "${_rn_patched}/pitch.c")
target_include_directories(vc_rnnoise PRIVATE "${_rn}")
target_include_directories(vc_rnnoise SYSTEM PUBLIC "${rnnoise_SOURCE_DIR}/include")
target_compile_definitions(vc_rnnoise PRIVATE _USE_MATH_DEFINES)
vc_third_party_quiet(vc_rnnoise)
if(NOT MSVC)
  find_library(VC_LIBM m)
  if(VC_LIBM)
    target_link_libraries(vc_rnnoise PUBLIC ${VC_LIBM})
  endif()
endif()

# --- PocketSphinx ------------------------------------------------------------
option(VC_ENABLE_SPEECH "Keyword spotting (PocketSphinx) for the Keyword trigger node" ON)
if(VC_ENABLE_SPEECH)
  set(_ps "${pocketsphinx_SOURCE_DIR}")
  set(_ps_gen "${CMAKE_CURRENT_BINARY_DIR}/pocketsphinx-generated")
  include(CheckTypeSize)
  check_type_size(long VC_PS_SIZEOF_LONG)
  set(_ps_cfg "/* Generated by cmake/ThirdPartyVoice.cmake */\n#define HAVE_LONG_LONG 1\n#define SIZEOF_LONG_LONG 8\n#define SIZEOF_LONG ${VC_PS_SIZEOF_LONG}\n#define HAVE_STDINT_H 1\n#define DEFAULT_RADIX 12\n")
  file(WRITE "${_ps_gen}/include/pocketsphinx/sphinx_config.h.tmp" "${_ps_cfg}")
  configure_file("${_ps_gen}/include/pocketsphinx/sphinx_config.h.tmp" "${_ps_gen}/include/pocketsphinx/sphinx_config.h" COPYONLY)
  set(_ps_cfg2 "${_ps_cfg}#define HAVE_SNPRINTF 1\n#define HAVE_SYS_TYPES_H 1\n#define HAVE_SYS_STAT_H 1\n#ifndef _WIN32\n#define HAVE_UNISTD_H 1\n#define HAVE_POPEN 1\n#endif\n#define PACKAGE_NAME \"PocketSphinx\"\n#define PACKAGE_VERSION \"5.0.4\"\n#define PACKAGE_STRING \"PocketSphinx 5.0.4\"\n")
  file(WRITE "${_ps_gen}/config.h.tmp" "${_ps_cfg2}")
  configure_file("${_ps_gen}/config.h.tmp" "${_ps_gen}/config.h" COPYONLY)

  set(_ps_sources
    acmod.c allphone_search.c bin_mdef.c
    common_audio/vad/vad_gmm.c common_audio/vad/webrtc_vad.c common_audio/vad/vad_filterbank.c
    common_audio/vad/vad_core.c common_audio/vad/vad_sp.c
    common_audio/signal_processing/division_operations.c common_audio/signal_processing/resample_48khz.c
    common_audio/signal_processing/resample.c common_audio/signal_processing/resample_fractional.c
    common_audio/signal_processing/downsample_fast.c common_audio/signal_processing/min_max_operations.c
    common_audio/signal_processing/cross_correlation.c common_audio/signal_processing/vector_scaling_operations.c
    common_audio/signal_processing/resample_by_2_internal.c common_audio/signal_processing/energy.c
    common_audio/signal_processing/spl_inl.c common_audio/signal_processing/get_scaling_square.c
    dict2pid.c dict.c
    fe/fe_sigproc.c fe/fixlog.c fe/fe_warp_inverse_linear.c fe/fe_noise.c fe/fe_warp.c fe/fe_interface.c
    fe/fe_warp_affine.c fe/yin.c fe/fe_warp_piecewise_linear.c
    feat/cmn.c feat/agc.c feat/cmn_live.c feat/feat.c feat/lda.c
    fsg_history.c fsg_lextree.c fsg_search.c hmm.c kws_detections.c kws_search.c
    lm/lm_trie_quant.c lm/ngram_model_trie.c lm/fsg_model.c lm/jsgf.c lm/ngram_model_set.c lm/ngrams_raw.c
    lm/jsgf_scanner.c lm/bitarr.c lm/ngram_model.c lm/lm_trie.c lm/jsgf_parser.c
    mdef.c ms_gauden.c ms_mgau.c ms_senone.c ngram_search.c ngram_search_fwdflat.c ngram_search_fwdtree.c
    phone_loop_search.c pocketsphinx.c ps_alignment.c ps_config.c ps_endpointer.c ps_lattice.c ps_mllr.c
    ps_vad.c ptm_mgau.c s2_semi_mgau.c state_align_search.c tmat.c
    util/strfuncs.c util/dtoa.c util/case.c util/filename.c util/slamch.c util/cmd_ln.c util/blas_lite.c
    util/blkarray_list.c util/vector.c util/mmio.c util/hash_table.c util/err.c util/ckd_alloc.c
    util/slapack_lite.c util/matrix.c util/bio.c util/heap.c util/priority_queue.c util/bitvec.c
    util/profile.c util/errno.c util/logmath.c util/glist.c util/f2c_lite.c util/listelem_alloc.c util/pio.c
    util/genrand.c util/soundfiles.c)
  list(TRANSFORM _ps_sources PREPEND "${_ps}/src/")
  add_library(vc_pocketsphinx STATIC ${_ps_sources})
  target_include_directories(vc_pocketsphinx PRIVATE "${_ps_gen}" "${_ps}/src")
  target_include_directories(vc_pocketsphinx SYSTEM PUBLIC "${_ps}/include" "${_ps_gen}/include")
  target_compile_definitions(vc_pocketsphinx PRIVATE HAVE_CONFIG_H)
  vc_third_party_quiet(vc_pocketsphinx)
  if(NOT MSVC)
    target_compile_options(vc_pocketsphinx PRIVATE -fno-sanitize=all)
    if(VC_LIBM)
      target_link_libraries(vc_pocketsphinx PUBLIC ${VC_LIBM})
    endif()
  endif()

  # Model: en-us acoustic model + pronunciation dictionary, zipped for embedding.
  set(VC_SPEECH_MODEL_DIR "${_ps}/model/en-us" CACHE INTERNAL "PocketSphinx en-us model directory (tests)")
  set(_stage "${CMAKE_CURRENT_BINARY_DIR}/speech-stage")
  set(VC_SPEECH_ZIP "${CMAKE_CURRENT_BINARY_DIR}/generated/speech-en-us.zip" CACHE INTERNAL "Zipped speech model")
  if(NOT EXISTS "${VC_SPEECH_ZIP}")
    file(REMOVE_RECURSE "${_stage}")
    file(MAKE_DIRECTORY "${_stage}/en-us")
    file(GLOB _am "${_ps}/model/en-us/en-us/*")
    file(COPY ${_am} DESTINATION "${_stage}/en-us/acoustic")
    file(COPY "${_ps}/model/en-us/cmudict-en-us.dict" DESTINATION "${_stage}/en-us")
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${VC_SPEECH_ZIP}" --format=zip en-us
                    WORKING_DIRECTORY "${_stage}" RESULT_VARIABLE _zip_result)
    if(NOT _zip_result EQUAL 0)
      message(FATAL_ERROR "Could not create ${VC_SPEECH_ZIP}")
    endif()
  endif()
endif()
