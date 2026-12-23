#pragma once
#include "math3d.h"
#include <stdbool.h>

#define PORTAL_HALF_W 28.0f
#define PORTAL_HALF_H 48.0f

typedef struct {
    bool active;
    int id;          // 0 = Blue, 1 = Orange
    Vec3 center;     // slightly offset from surface
    Vec3 surfacePos; // exact hit point on surface
    Vec3 normal;     // outward unit normal
    Vec3 right;      // right x up = normal
    Vec3 up;
    int cluster;     // BSP PVS cluster just in front of portal
    int attachedEnt; // entity index if placed on a dynamic func_brush, else -1
    float openAnim;  // 0..1 opening scale animation
    float fizzleAnim;
} Portal;

extern Portal g_portals[2];
extern bool g_aimPortalable;
extern int g_lastFiredPortal; // -1 = none, 0 = blue, 1 = orange

void portal_reset(void);
void portal_update(float dt);
void portal_update_aim(void);
bool portal_aim_is_portalable(Vec3 eye, Vec3 dir);

// Attempt to place portal id (0=blue, 1=orange) from eye along dir (playerYaw for floor/ceiling alignment)
bool portal_fire(int id, Vec3 eye, Vec3 dir, float playerYawDeg);
// Force place a pre-placed map portal (prop_portal)
void portal_place_direct(int id, Vec3 pos, float pitchDeg, float yawDeg, float rollDeg);
void portal_fizzle_all(void);
void portal_on_entity_moved(int entIdx, Vec3 delta, bool rotated);
void portal_on_entity_disabled(int entIdx);

bool portal_both_active(void);

// Coordinate transforms from portal A (inIdx) to portal B (1 - inIdx)
Vec3 portal_transform_point(int inIdx, Vec3 p);
Vec3 portal_transform_dir(int inIdx, Vec3 d);

// Collision carving helpers (called by map.c / entity.c)
bool portal_should_carve_hit(Vec3 hitPos, Vec3 hitNormal, Vec3 halfExt);
bool portal_brush_is_carved(int brushIdx, Vec3 pos, Vec3 halfExt, Vec3 brushOffset);
bool portal_rotated_ent_is_carved(int entIdx, Vec3 pos, Vec3 halfExt, Vec3 worldNorm);

// Check if an entity moving from prevPos to *pos crossed a portal; if so transforms *pos, *vel, *yaw, *pitch
bool portal_check_teleport(Vec3 prevPos, Vec3* pos, Vec3* vel, float* pitchDeg, float* yawDeg, bool isPlayer);
extern int g_lastTeleportPortal;

// Helpers for grabbing/pushing physics props through portals without portal interference
bool portal_point_near_any(Vec3 p, float radius);
bool portal_ray_enter(Vec3 eye, Vec3 dir, float maxDist, int* outInIdx, Vec3* outExitEye, Vec3* outExitDir, float* outRemainDist);
