# SoLoud - https://github.com/jarikomppa/soloud/
# Local patches (keep them when updating SoLoud): Bus has a destructor that stops its voices
# (src/core/soloud_bus.cpp: AudioSource's own destructor ran after the Bus part was destroyed, and
# ~BusInstance read the destroyed Bus); AlignedFloatBuffer::clear() leaves an uninitialised buffer
# alone (src/core/soloud.cpp: the nosound backend cleared it with memset of a null pointer);
# postinit_internal frees the resample arrays of an earlier init (src/core/soloud.cpp: re-inits leaked them).
# SoLoud's own stb_vorbis.c is compiled here, not the stock copy (stb has none): it reads through SoLoud's
# File (soloud_file_hack_on.h), which WavStream hands it; the stock one took that File* for a FILE* and
# every streamed or compressed-in-memory Ogg aborted.
# WavStreamInstance::seek lands on its frame in every format with the decoder's own seek
# (src/audiosource/wav/soloud_wavstream.cpp: it tested a union member set for every format and handed
# WAV, FLAC and MP3 decoders to stb_vorbis_seek at each loop wrap; Ogg dropped the sought frame), and a
# streamed Ogg ends at its last granule (getAudio played the frames stb_vorbis decodes past it).
# Wav's loaders stay within the clip (src/audiosource/wav/soloud_wav.cpp: loadogg wrote the frames
# stb_vorbis decodes past the last granule beyond mData; loadwav and loadflac copied whole blocks after
# a short read, stale or uninitialised floats).
# A voice that ends plays its last block to the end (src/core/soloud.cpp mixBus_internal: it was stopped
# at the end of the mix call that read that block, dropping what the block still held).
# A bus never reads ahead (src/core/soloud.cpp mixBus_internal: a voice at step 1 with autostop off, the
# engine's buses, reads only the frames the call still needs; a voice started into a bus was mixed at the
# bus's next 512-frame block, up to 511 frames late, and seen ended up to a block early).
# A mix flushes denormals only while it runs (src/core/soloud.cpp mix_internal: flush-to-zero and
# denormals-are-zero were turned on once per process in the first thread that mixed and never restored,
# so a main thread that mixed, on the null or deterministic driver, flushed denormals from then on).
# FILTERS_PER_STREAM is 9, upstream 8 (include/soloud.h): a mixer group's bus holds its 8 effects and
# its level meter after them (engine/core/audio/AudioMixer.cpp METER_SLOT). An Audio Source's own
# effects (engine/core/audio/SourceEffects.cpp, at most 4) use the first slots of each voice they wrap.
# BiquadResonantFilterInstance::filterChannel keeps its coefficients and state in locals
# (src/filter/soloud_biquadresonantfilter.cpp: the buffer may alias the members, so the loop reloaded
# and stored them every sample; the arithmetic and its order are unchanged): a low-pass on each of
# many source voices (S97 REQ-36).
# Soloud::mMixedFrames counts the frames mix_internal mixed since the backend's init, under the audio mutex,
# and Soloud::mBackendLatencyFrames holds the miniaudio device's period x periods (include/soloud.h,
# src/core/soloud.cpp postinit_internal and mix_internal, src/backend/miniaudio/soloud_miniaudio.cpp):
# AudioSystem::getDspTime and getOutputLatency, a rhythm game's clock.
# The mix reads its global state (mFlags, the post-clip scaler, the global volume and its fader, the stream
# time) under the audio mutex it already takes, and clips with that snapshot after the unlock; setGlobalVolume
# and setPostClipScaler take the mutex (src/core/soloud.cpp mix_internal and clip_internal, include/soloud.h,
# src/core/soloud_core_setters.cpp): stock SoLoud read that state outside the mutex, so those setters and
# AudioSystem's output stage (mFlags, set under the mutex) raced the mixer thread (TSan,
# PersistenceTest.PlayingSoundKeepsItsVoice). fadeGlobalVolume and getGlobalVolume still take no lock: the
# engine calls neither. The NoSound backend's running flag is atomic (src/backend/nosound/soloud_nosound.cpp): its
# mixing thread read it while deinit cleared it.
# soloud.h declares OutputDebugStringA, which SOLOUD_ASSERT calls on MSVC, instead of including
# <windows.h> (include/soloud.h): the engine's public headers include soloud.h, and windows.h's macros
# (near, far, min, max, ERROR, TRANSPARENT...) broke the engine sources that include them.
# Virtual voices: a voice the mix does not read (past mMaxActiveVoices, or 3D-inaudible) keeps its time
# (src/core/soloud.cpp advanceHeldVoices_internal, once per mix_internal; AudioSourceInstance::skipHeld and
# applyHeld with mHeldFrames and mPendingFrames in include/soloud_audiosource.h and
# src/core/soloud_audiosource.cpp; WavInstance::skipHeld moves its offset, WavStreamInstance seeks once
# when mixed again): upstream left it where it was, so a one-shot past Max Real Voices played late and a
# far 3D sound went on from where it went silent. Its start delay counts down, a loop wraps at its loop
# point, one that does not loop ends at its end (stopVoice_internal, as a natural end), and under a paused
# bus it stands still.
# Effect tails (S97 REQ-47): after a natural end a voice with mTailSeconds > 0 plays its filters on silence for
# that long (an Audio Source's own echo or reverb rings out) under a new play index, so the handle the engine
# holds is invalid at the dry end as upstream (include/soloud_audiosource.h mTailSeconds, mTailOf, mTailFrames,
# mTailPlayed, mTailGain, set in the constructor, src/core/soloud_audiosource.cpp; include/soloud.h and
# src/core/soloud_core_setters.cpp setVoiceTail, src/core/soloud_core_getters.cpp getVoiceTail and
# getTailVoiceCount, src/core/soloud.cpp startTail_internal). Upstream lines touched, each for a reason:
# mixBus_internal's end test at the start of a block (an ended voice with a tail does not break: it counts the
# block, starts the tail on its first one, and sets the fade gain of its last tenth, at most 1 s) and its stop
# test after panAndExpand (it stops once the tail is played); updateVoiceVolume_internal multiplies by
# mTailGain (1 for every other voice; src/core/soloud_core_voiceops.cpp); calcActiveVoices_internal's partial
# sort ranks a tail below every other voice (activeVoiceRank_internal), so past mMaxActiveVoices the tail is
# the one held, and advanceHeldVoices_internal stops a held tail (it is not heard); findFreeVoice_internal,
# with every voice taken, stops a tail before the oldest voice (a second pass that runs only then). A voice
# with mTailSeconds 0 pays one compare in each of the two end tests in the call where it ends, a multiply by
# 1 when its volume changes, one compare a mix while it is held, one a comparison of the sort past
# mMaxActiveVoices, and nothing per block it plays; an inaudible-ticked voice ends at its end as upstream.
# stb_vorbis reads a codebook with no entries (src/audiosource/wav/stb_vorbis.c start_decoder, two
# `JasperEngine patch` lines): setup_malloc returns NULL for 0 bytes, which start_decoder took for out of memory,
# so a file with such a book did not open; OptiVorbis 0.3.2 writes one for every book its packets never use, and
# FFmpeg plays those files. A book with no entries is accepted only while no packet decodes with it: one that
# does still fails (codebook_decode_scalar_raw finds no codeword and returns -1; its callers end the packet).
# This departs from upstream on purpose: nothings/stb PR #1990 (the same change, by OptiVorbis's author) was
# closed unmerged, and stb's dev branch treats a book with no entries as a malformed file. Whoever updates
# stb_vorbis re-applies these two lines or drops them knowingly (SoloudOggCodebooks tests fail without them).
# stb_vorbis takes its position from the first page that gives one after the start or a seek, then follows the
# decode (src/audiosource/wav/stb_vorbis.c vorbis_decode_packet_rest, current_loc_from_page, reset wherever
# current_loc_valid is): it re-took every page's granule position, and FFmpeg's Ogg muxer writes a page that ends
# on a long block followed by a short one 448 frames past the Vorbis count, so such a page just before the last
# made the end trim cut 448 of the clip's last frames (every FFmpeg-encoded Ogg whose paging lands that way).
# Upstream stb has no fix: nothings/stb issue #1891 describes the same offset and was closed without a change.
# libvorbis would end such a file short as well (by reading lib/block.c vorbis_synthesis_blockin: it adopts each
# page's granule and strips the excess at end of stream), so this is a lenient reading of what FFmpeg's muxer
# writes, chosen because the frames are in the file; a seek still takes its position from the first page it reads.
# One capture device beside the playback one, through the same miniaudio (include/soloud.h CAPTURE_RESULT and
# miniaudio_capture_*, src/backend/miniaudio/soloud_miniaudio.cpp): the engine's Microphone
# (docs/specs/microphone-capture.md R14). Its own context, which on iOS leaves the audio session's category
# alone (the engine switches it while it records); mono float frames to a callback on miniaudio's thread; a
# device that stopped by itself or an interruption is reported lost. Without WITH_MINIAUDIO: CAPTURE_NOT_IMPLEMENTED.

include_directories ("${CMAKE_CURRENT_SOURCE_DIR}/include")

include_directories ("${CMAKE_CURRENT_SOURCE_DIR}/../stb")

set(SOLOUD_PLATFORM_LIBS)

add_library(

    soloud

    STATIC

    src/core/soloud_audiosource.cpp
    src/core/soloud_bus.cpp
    src/core/soloud_core_3d.cpp
    src/core/soloud_core_basicops.cpp
    src/core/soloud_core_faderops.cpp
    src/core/soloud_core_filterops.cpp
    src/core/soloud_core_getters.cpp
    src/core/soloud_core_setters.cpp
    src/core/soloud_core_voicegroup.cpp
    src/core/soloud_core_voiceops.cpp
    src/core/soloud_fader.cpp
    src/core/soloud_fft_lut.cpp
    src/core/soloud_fft.cpp
    src/core/soloud_file.cpp
    src/core/soloud_filter.cpp
    src/core/soloud_misc.cpp
    src/core/soloud_queue.cpp
    src/core/soloud_thread.cpp
    src/core/soloud.cpp

    src/audiosource/wav/dr_impl.cpp
    src/audiosource/wav/soloud_wav.cpp
    src/audiosource/wav/soloud_wavstream.cpp
    # SoLoud's copy, which reads through SoLoud's File with soloud_file_hack_on.h: WavStream hands
    # stb_vorbis a SoLoud File*, which a stock copy takes for a FILE*
    src/audiosource/wav/stb_vorbis.c

    src/backend/miniaudio/soloud_miniaudio.cpp
    src/backend/nosound/soloud_nosound.cpp
    # the null driver: the editor's Recorder mixes offline in step with the game (S27 R29)
    src/backend/null/soloud_null.cpp

    src/filter/soloud_bassboostfilter.cpp
    src/filter/soloud_biquadresonantfilter.cpp
    src/filter/soloud_dcremovalfilter.cpp
    src/filter/soloud_duckfilter.cpp
    src/filter/soloud_echofilter.cpp
    src/filter/soloud_eqfilter.cpp
    src/filter/soloud_fftfilter.cpp
    src/filter/soloud_flangerfilter.cpp
    src/filter/soloud_freeverbfilter.cpp
    src/filter/soloud_lofifilter.cpp
    src/filter/soloud_robotizefilter.cpp
    src/filter/soloud_waveshaperfilter.cpp
)

if(APPLE)
    set_source_files_properties(src/backend/miniaudio/soloud_miniaudio.cpp PROPERTIES XCODE_EXPLICIT_FILE_TYPE "sourcecode.cpp.objcpp")
    
    find_library(AV_FOUNDATION_LIBRARY AVFoundation)
    find_library(AUDIOTOOLBOX_LIBRARY AudioToolbox)

    list(APPEND SOLOUD_PLATFORM_LIBS
        ${AV_FOUNDATION_LIBRARY} ${AUDIOTOOLBOX_LIBRARY}
    )
endif()

# no device (CI, servers, headless boxes): NoSound mixes in its own thread with no output,
# Null on the main thread (AudioSystem; audio-mixer spec A14)
target_compile_definitions(soloud PRIVATE WITH_NOSOUND WITH_NULL)

find_package(Threads REQUIRED)
target_link_libraries(soloud PRIVATE Threads::Threads)
target_compile_definitions(soloud PRIVATE WITH_NULL)

if(EMSCRIPTEN AND EMSCRIPTEN_THREAD_SUPPORT)
	target_compile_options(soloud PRIVATE -pthread)
endif()

target_link_libraries(
        soloud

        PUBLIC

        stb
        ${SOLOUD_PLATFORM_LIBS}
)
