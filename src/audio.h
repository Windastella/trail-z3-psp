#ifndef ZELDA3_AUDIO_H_
#define ZELDA3_AUDIO_H_

#include "types.h"
#include "coop_state.h"

// Things for msu
bool ZeldaIsPlayingMusicTrack(uint8 track);
bool ZeldaIsPlayingMusicTrackWithBug(uint8 track);
void ZeldaPlayMsuAudioTrack(uint8 track);
bool ZeldaIsMusicPlaying();
// Read the last completed audio state without taking the APU mutex.
bool ZeldaReadMusicPlayingSnapshot(void);

void ZeldaEnableMsu(uint8 enable);

void ZeldaRenderAudio(int16 *audio_buffer, int samples, int channels);
void ZeldaDiscardUnusedAudioFrames();
void ZeldaRestoreMusicAfterLoad_Locked(bool is_reset);
void ZeldaSaveMusicStateToRam_Locked();
void ZeldaPushApuState();

void ZeldaRecordCoopAudio(uint8 music, uint8 ambient, uint8 sfx1, uint8 sfx2);
void ZeldaCaptureCoopAudio(CoopAudioState *out);
void ZeldaResetCoopGuestAudio(void);
void ZeldaPlayCoopAudio(const CoopAudioState *state);

#endif  // ZELDA3_AUDIO_H_
