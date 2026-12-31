#pragma once
#include "math3d.h"
#include "model.h"
#include "map.h"
#include <stdbool.h>
#include <stdint.h>

#define MAX_ENTITIES       768
#define MAX_STATIC_PROPS   1024
#define MAX_OUT_POOL       6144
#define MAX_IO_QUEUE       384
#define MAX_ENERGYBALLS    8
#define MAX_ROCKETS        4
#define MAX_OVERLAY_QUADS  128
#define MAX_TEMPLATE_POOLS 72

typedef enum {
    ENT_UNKNOWN = 0,
    ENT_PROP_STATIC,
    ENT_PROP_DYNAMIC,
    ENT_PROP_PHYSICS,
    ENT_FUNC_DOOR,
    ENT_FUNC_MOVELINEAR,
    ENT_FUNC_ROTATING,
    ENT_FUNC_BRUSH,
    ENT_FUNC_TRACKTRAIN,
    ENT_FUNC_BUTTON,
    ENT_TRIGGER_ONCE,
    ENT_TRIGGER_MULTIPLE,
    ENT_TRIGGER_CLEANSER,
    ENT_TRIGGER_CHANGELEVEL,
    ENT_TRIGGER_HURT,
    ENT_TRIGGER_PUSH,
    ENT_TRIGGER_LOOK,
    ENT_FUNC_NOPORTAL,
    ENT_PORTAL_DETECTOR,
    ENT_PROP_PORTAL,
    ENT_WEAPON_PORTALGUN,
    ENT_LOGIC_RELAY,
    ENT_LOGIC_AUTO,
    ENT_LOGIC_TIMER,
    ENT_MATH_COUNTER,
    ENT_LOGIC_BRANCH,
    ENT_LOGIC_CASE,
    ENT_LOGIC_COMPARE,
    ENT_LOGIC_AUTOSAVE,
    ENT_POINT_TEMPLATE,
    ENT_ENTITY_MAKER,
    ENT_PATH_TRACK,
    ENT_ENERGY_LAUNCHER,
    ENT_ENERGY_CATCHER,
    ENT_TURRET,
    ENT_ROCKET_TURRET,
    ENT_PORTAL_CREDITS,
    ENT_CHOREO_SCENE,
    ENT_AMBIENT_GENERIC,
    ENT_TEXTURE_TOGGLE,
    ENT_OVERLAY_ACCESSOR,
    ENT_CLIENTCOMMAND,
    ENT_INFO_TARGET,
    ENT_TRIGGER_GRAVITY,
    ENT_VGUI_SCREEN,
    ENT_SECURITY_CAMERA,
} EntKind;

typedef enum {
    END_NONE = 0,
    END_GLADOS_DESTROY,
    END_PARKING_LOT,
    END_CAKE_ROOM,
} EndingPhase;

typedef struct {
    P3Model* model;
    Vec3 origin;
    Vec3 angles;
    Vec3 mn, mx;     // precomputed world bounding box
    float amb[3];    // precomputed leaf ambient color (zero BSP lookup per frame!)
    int skin;
    int cluster;
    uint8_t lodClass; // 0=normal, 1=heavy decorative clutter (pipes/handrails/chairs/fans), 2=clear tubes/fences
    bool hasCol;
    bool isGrate;    // blocks players/cubes (MASK_SOLID), lets portals & turret lasers pass (MASK_SHOT_PORTAL)
    bool submerged;
    float submergedZ;
    Vec3 colMin, colMax;
} StaticProp;

typedef struct {
    char event[28];
    char target[48];
    char input[28];
    char param[32];
    float delay;
    bool once;
    bool fired;
} EntOutput;

typedef struct {
    bool used;
    int entIdx;
    Vec3 p[4];       // 4 world corners (offset slightly along normal)
    float u[4], v[4];
    P3Tex* altTex;   // frame 1 (_f1) orange dot / checkmark texture
} OverlayQuad;

typedef struct {
    bool used;
    bool enabled;
    bool solid;
    bool visible;
    bool isTemplate;
    bool isClone;
    EntKind kind;
    char classname[40];
    char targetname[48];
    uint32_t saveKey;

    Vec3 origin;
    Vec3 baseOrigin;
    Vec3 angles;     // pitch, yaw, roll
    Vec3 baseAngles;
    Vec3 parentBaseOrigin;
    Vec3 parentBaseAngles;
    Vec3 vel;
    Vec3 halfExt;    // physics/trigger AABB
    Vec3 bboxCenter;
    Vec3 moveDir;
    float moveDist;
    float rotDist;
    float speed;
    float progress;  // 0..1 for doors/movelinear
    float targetProg;
    float waitTime;
    float timer;
    float ballLife;
    int   ballCount;

    int brushModel;  // >0 if brush entity (*N)
    P3Model* model;
    int skin;
    int spawnflags;
    int portalId;    // 0 or 1 for prop_portal
    int counterVal;
    int counterMax;
    int counterMin;
    bool touching;
    bool held;
    bool onGround;
    bool sleeping;
    float sleepTimer;
    int16_t cluster;
    int16_t lastTouchEnt;
    uint8_t lodClass;
    bool motionDisabled;
    bool locked;
    bool tipped;
    bool turretAlerted;
    bool turretSeesPl;
    bool hasLaser;
    bool hasElevChild;
    uint8_t turretState;      // 0=IDLE, 1=DEPLOYING, 2=FIRING, 3=SEARCHING, 4=RETRACTING, 5=PICKED_UP, 6=TIPPED_PANIC, 7=DEAD
    uint8_t turretPose;       // 0=@idle, 1=@deploy, 2=@idlealert, 3=@fire, 4=@carry_pose
    float turretStateTimer;
    float turretVoCooldown;
    float turretScanTimer;
    float turretLaserTimer;
    Vec3 laserEnd;
    uint8_t portalDetMask;
    bool isCube;
    bool isFireHurt;
    int8_t coreType;          // prop_glados_core: 0=Curiosity, 1=Anger, 2=Cake, 3=Morality, -1=none
    bool isDropperCover;
    bool isBedCover;
    bool isElevatorBody;
    bool isElevatorDoor;
    bool isIncineratorDoor;
    bool isRadio;
    bool isToilet;
    bool isBallCatcher;
    bool isBoxTrigger;
    bool isMissileTrigger;
    bool isRocketTube;
    bool isRotating;
    bool isBreakable;
    bool isGladosBody;
    bool isGladosCore;
    bool useAltPath;
    bool pathDisabled;
    bool hasPropCollider;
    bool isGrate;    // blocks players/cubes (MASK_SOLID), lets portals & turret lasers pass (MASK_SHOT_PORTAL)
    Vec3 colMin, colMax;
    bool canFirePortal1, canFirePortal2;

    char nextMap[48];
    char target[48];
    char altTarget[48];
    char parentName[48];
    char sceneBase[48];
    char caseVals[8][16];
    int templatePoolIdx; // index into point_template 16-slot name table, or -1
    int overlayIdx;      // index into g_overlayQuads, or -1
    int parentIdx;
    bool scenePlaying;
    bool sceneHasAudio;

    int firstOutput;
    int numOutputs;
} Entity;

typedef struct {
    Vec3 pos;
    Vec3 vel;
    float pitch;
    float yaw;
    bool crouched;
    bool forcedCrouch;
    bool inChutePush;
    float gravityScale;
    bool onGround;
    bool hasPortalGun;
    bool canBlue;
    bool canOrange;
    int heldEnt;
    float stepTimer;
    float gunRecoil;
    float gunBob;
    float teleportCooldown;
    float poisonTimer;
    float poisonHurtTick;
    bool inPoison;
    bool inFire;
    float fireTimer;
    float health;
    float hurtTimer;
    float hurtFlash;
    bool  dead;
    float deathTimer;
    char  deathMsg[64];
    Vec3 spawnPos;
    float spawnYaw;
    Vec3 checkpointPos;
    float checkpointYaw;
    bool hasCheckpoint;
    char hudMessage[96];
    float hudMsgTimer;
} Player;

typedef struct {
    bool active;
    bool isInfinite;
    int launcherEnt;
    Vec3 pos;
    Vec3 vel;
    float life;
    float propBounceCooldown;
    int bounces;
} EnergyBall;

typedef struct {
    bool active;
    int turretEnt;
    Vec3 pos;
    Vec3 vel;
    float life;
} Rocket;

extern Entity g_ents[MAX_ENTITIES];
extern int g_entCount;
extern int g_turretCount;
extern EntOutput g_outPool[MAX_OUT_POOL];
extern int g_outPoolCount;
extern StaticProp g_staticProps[MAX_STATIC_PROPS];
extern int g_staticPropCount;
extern OverlayQuad g_overlayQuads[MAX_OVERLAY_QUADS];
extern int g_overlayQuadCount;
extern Player g_player;
extern EnergyBall g_balls[MAX_ENERGYBALLS];
extern Rocket g_rockets[MAX_ROCKETS];
extern char g_pendingMapChange[64];
extern bool g_pendingAutosave;
extern float g_portalTimer;
extern bool g_portalTimerActive;
extern float g_playTimeSec;
extern bool g_inCredits;
extern float g_creditsTime;
extern bool g_neurotoxinActive;
extern float g_neurotoxinTimer;
extern float g_neurotoxinMaxTime;
extern EndingPhase g_endingPhase;
extern float g_endingTimer;
extern float g_endingFade;
extern Vec3 g_endingCamPos;
extern float g_endingCamYaw;
extern float g_endingCamPitch;
extern float g_screenShake;
extern float g_wakeupTimer;

void entity_clear(void);
void entity_clear_io_queue(void);
int  entity_io_max(void);
bool entity_io_get(int idx, char* target, size_t tSz, char* input, size_t iSz, char* param, size_t pSz,
                   float* timer, uint32_t* selfKey, uint32_t* actKey);
int  entity_dynout_count(void);
bool entity_dynout_get(int idx, uint32_t* entKey, EntOutput* outCopy);
void entity_dynout_clear(void);
void entity_dynout_add(int entIdx, const EntOutput* outCopy);
void entity_rebuild_indices(void);
void entity_spawn_from_map(void);
void entity_sync_parents(void);
void entity_wake_near(Vec3 pos, float radius);
void entity_update(float dt);
void player_update(float dt, float moveFwd, float moveRight, bool jumpPressed, bool crouchHeld, bool usePressed, bool throwPressed);

void entity_trace_brushes(Vec3 start, Vec3 end, Vec3 halfExt, uint32_t mask, bool checkPortalCarve, TraceResult* tr);
bool entity_brush_portalable(int entIdx);
bool entity_in_noportal_volume(Vec3 p);
bool entity_ray_hits_fizzler(Vec3 a, Vec3 b);

void entity_fire_output(Entity* src, const char* eventName);
void entity_fire_output_ex(Entity* src, const char* eventName, const char* dynParam, int activatorIdx);
void entity_queue_input(const char* targetName, const char* inputName, const char* param, float delay);
void entity_queue_input_ex(const char* targetName, const char* inputName, const char* param, float delay, int selfIdx, int activatorIdx);

Vec3 player_eye_pos(void);
void player_show_msg(const char* msg, float duration);
bool entity_get_radio_pos(Vec3* outPos);
uint32_t entity_compute_save_key(const char* cls, const char* name, Vec3 baseOrigin);
