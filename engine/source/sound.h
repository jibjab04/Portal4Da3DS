#pragma once
#include "math3d.h"
#include <stdbool.h>

typedef enum {
    SND_PORTAL_BLUE = 0,
    SND_PORTAL_ORANGE,
    SND_PORTAL_OPEN,
    SND_PORTAL_FIZZLE,
    SND_PORTAL_INVALID,
    SND_PORTAL_ENTER,
    SND_PORTAL_EXIT,
    SND_BUTTON,
    SND_FALL_PAIN,
    SND_PICKUP,
    SND_DROP,
    SND_STEP1,
    SND_STEP2,
    SND_STEP3,
    SND_STEP4,
    SND_ENERGY_BOUNCE,
    SND_ENERGY_DISSOLVE,
    SND_TOILET_FLUSH,
    SND_ELEV_START,
    SND_ELEV_MOVE,
    SND_ELEV_STOP,
    SND_ELEV_CHIME,
    // Authentic HL2/Portal Sentry Turret SFX
    SND_TURRET_DEPLOY,
    SND_TURRET_RETRACT,
    SND_TURRET_PING,
    SND_TURRET_SHOOT1,
    SND_TURRET_SHOOT2,
    SND_TURRET_SHOOT3,
    SND_TURRET_DIE,
    // Authentic Valve Turret Voice Lines (11025Hz PCM16)
    SND_TURRET_VO_ACTIVE1,
    SND_TURRET_VO_ACTIVE2,
    SND_TURRET_VO_ACTIVE3,
    SND_TURRET_VO_SEARCH1,
    SND_TURRET_VO_SEARCH2,
    SND_TURRET_VO_SEARCH3,
    SND_TURRET_VO_RETIRE1,
    SND_TURRET_VO_RETIRE2,
    SND_TURRET_VO_PICKUP1,
    SND_TURRET_VO_PICKUP2,
    SND_TURRET_VO_PICKUP3,
    SND_TURRET_VO_TIPPED1,
    SND_TURRET_VO_TIPPED2,
    SND_TURRET_VO_DISABLED1,
    SND_TURRET_VO_DISABLED2,
    SND_TURRET_VO_DISABLED3,
    SND_TURRET_VO_FIZZLER,
    SND_COUNT
} SoundId;

void sound_init(void);
void sound_shutdown(void);
void sound_set_paused(bool paused);
void sound_play(SoundId id, float volume);
void sound_play_3d(SoundId id, float baseVol, Vec3 srcPos, float maxDist);
void sound_set_elevator_moving(bool moving, float volume);

// Streaming background music (.p3b) on NDSP channel 7
void sound_play_music(const char* trackName);
bool sound_play_music_oneshot(const char* trackName);
float sound_play_intro_full(void);
void sound_stop_intro_full(void);
void sound_stop_music(void);
void sound_update_music(void);
void sound_set_music_mix(float leftVol, float rightVol);
bool sound_music_active(void);
float sound_music_elapsed_sec(void);
float sound_music_duration_sec(void);
const char* sound_music_for_map(const char* mapName);

// Streaming GLaDOS voice lines (.p3v, 22050Hz mono 16-bit PCM) on NDSP channel 6
bool sound_play_voice(const char* sceneBase);
void sound_stop_voice(void);
void sound_update_voice(void);
bool sound_voice_active(void);
float sound_voice_remaining_sec(void);
const char* sound_current_subtitle(void);

// Dedicated streaming channel for Personality Cores (NDSP channel 9) so cores speak even while GLaDOS talks!
bool sound_play_core_voice(const char* voName);
void sound_stop_core_voice(void);
bool sound_core_voice_active(void);
