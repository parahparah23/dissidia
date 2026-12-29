#pragma once
// Minimal host audio sink: per-source FIFOs mixed to one 44.1kHz s16 stream, stereo
// or 5.1, played through SDL2 audio. Fed by the sceAudio* HLE handlers.
//
// Env:
//   PSPRECOMP_AUDIO=0            disable the sink entirely
//   PSPRECOMP_AUDIO_DUMP=<path>  append the mixed s16le stereo 44.1kHz PCM to
//                                <path> (raw, no header) for offline checks
//                                (six channels wide on 5.1; works with SDL_AUDIODRIVER=dummy too)
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

enum : int {
    PSP_AUDIO_SRC_CHANNEL0 = 0,   // sceAudioCh* channels 0..7
    PSP_AUDIO_SRC_OUTPUT2  = 8,   // sceAudioOutput2*
    PSP_AUDIO_SRC_COUNT    = 9,
};

// Queue `frames` frames. `pcm` is interleaved s16: stereo if channels==2,
// mono (duplicated to both sides) if channels==1, 5.1 (FL FR FC LFE BL BR) if 6. volL/volR use the PSP scale
// (0x8000 = unity). Never blocks. Safe from any thread.
void psp_audio_push(int source, const int16_t* pcm, int frames, int channels,
                    int volL, int volR);

// Play a sound of our own once, over the game's: mono s16 at 44.1 kHz, volume 1 = as it is. Any thread. The game knows nothing of it.
void psp_audio_play(std::shared_ptr<const std::vector<int16_t>> pcm, float volume);
// Those still playing fade out within 0.15 s.
void psp_audio_play_stop();

// Block the caller for one `frames`-frame grain of `source`. If the grain was
// queued (queued=true) and the sink is live this waits for the sink to drain
// (real backpressure); otherwise it sleeps to an absolute timeline.
//   PSPRECOMP_AUDIO_LAT_MS=N         queue depth held, in ms (default 64)
//   PSPRECOMP_AUDIO_ADAPT=1          the depth follows what this machine needs, 64 down to 28 ms (psp_audio_depth.h),
//                                    with a device buffer of 512 frames; 64 ms again after a load and in a linked session.
//                                    Off when PSPRECOMP_AUDIO_LAT_MS is given
//   PSPRECOMP_AUDIO_DEV_SAMPLES=N    SDL device buffer in frames (default 1024)
//   PSPRECOMP_AUDIO_STATS=1          [AUDIO] underrun/ring-fill line every 5 s
void psp_audio_pace(int source, int frames, bool queued);

// The game is about to run a step longer than the queue lasts (a fighter's files in the middle of a fight): 160 ms are
// kept queued for the next 200 ms. Call it every frame until the step is over; any thread.
void psp_audio_lead();

// Frames currently queued for `source` (sceAudioGetChannelRestLength).
size_t psp_audio_queued_frames(int source);

// Master volume, percent 0..100 (default 100 = bit-exact passthrough). Scales the
// final mixed output; applies immediately; any thread. Settings key "volume"
// (Settings > System > Master Volume),
void psp_audio_set_master_volume(int percent);
int psp_audio_master_volume();
// The scaling itself (exposed for tests): s[i] = s[i] * percent / 100, no-op at >= 100.
void psp_audio_apply_gain(int16_t* s, size_t n, int percent);

// Mute while the game window is not focused (settings key "mute_unfocused", default on). The event loop reports the window's focus.
void psp_audio_set_mute_unfocused(bool on);
bool psp_audio_mute_unfocused();
void psp_audio_set_window_focused(bool focused);

// Speakers (settings key "speakers"): 0 = as many as the system's default device has, 2 or 6. Changes at once.
void psp_audio_set_speakers(int mode);
int psp_audio_speakers();
// What the open device gets: 2 or 6 channels.
int psp_audio_channels();

// The console's reverb (settings key "reverb", default on).
void psp_audio_set_reverb(bool on);
bool psp_audio_reverb();
// The game layer picks the reverb type for the place the game is in (-1 = none) instead of the guest's __sceSasRevType.
void psp_audio_set_place_reverb(int (*type)());

// The direction of a sound voice round the listener, for 5.1 speakers: radians, 0 ahead, +pi/2 right, pi behind. A new
// sound in the voice starts without one.
void psp_sas_set_direction(int voice, float angle);
// The mixer's own version of the grain it just wrote at guest offset `off` (reverb, 5.1), or null: play the guest's buffer.
const int16_t* psp_sas_take_host_mix(uint32_t off, int frames, int* channels, std::vector<int16_t>& hold);
