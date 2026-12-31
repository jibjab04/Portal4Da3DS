#include "portal.h"
#include "map.h"
#include "entity.h"
#include "sound.h"
#include <math.h>
#include <string.h>

Portal g_portals[2];
int g_lastTeleportPortal = -1;
int g_lastFiredPortal = -1;
bool g_aimPortalable = false;

void portal_reset(void) {
    memset(g_portals, 0, sizeof(g_portals));
    g_portals[0].id = 0;
    g_portals[1].id = 1;
    g_portals[0].attachedEnt = -1;
    g_portals[1].attachedEnt = -1;
    g_lastFiredPortal = -1;
    g_aimPortalable = false;
}

bool portal_both_active(void) {
    return g_portals[0].active && g_portals[1].active;
}

void portal_update(float dt) {
    for (int i = 0; i < 2; i++) {
        if (g_portals[i].active && g_portals[i].openAnim < 1.0f) {
            g_portals[i].openAnim += dt * 7.5f;
            if (g_portals[i].openAnim > 1.0f) g_portals[i].openAnim = 1.0f;
        }
    }
}

void portal_update_aim(void) {
    if (g_player.hasPortalGun) {
        Vec3 fwd;
        angles_to_basis(g_player.pitch, g_player.yaw, 0.0f, &fwd, NULL, NULL);
        g_aimPortalable = portal_aim_is_portalable(player_eye_pos(), fwd);
    } else {
        g_aimPortalable = false;
    }
}

void portal_fizzle_all(void) {
    bool did = false;
    // Never fizzle a fixed map portal color that the player doesn't own yet (e.g. orange portal in Ch 02-10!)
    if (g_portals[0].active && g_player.canBlue) {
        g_portals[0].active = false;
        g_portals[0].attachedEnt = -1;
        if (g_lastFiredPortal == 0) g_lastFiredPortal = -1;
        did = true;
    }
    if (g_portals[1].active && g_player.canOrange) {
        g_portals[1].active = false;
        g_portals[1].attachedEnt = -1;
        if (g_lastFiredPortal == 1) g_lastFiredPortal = -1;
        did = true;
    }
    if (did) {
        sound_play(SND_PORTAL_FIZZLE, 0.8f);
    }
}

void portal_on_entity_moved(int entIdx, Vec3 delta, bool rotated) {
    if (entIdx < 0) return;
    for (int i = 0; i < 2; i++) {
        Portal* p = &g_portals[i];
        if (!p->active || p->attachedEnt != entIdx) continue;
        if (rotated) {
            p->active = false;
            p->attachedEnt = -1;
            if (g_lastFiredPortal == i) g_lastFiredPortal = g_portals[1 - i].active ? (1 - i) : -1;
            sound_play(SND_PORTAL_FIZZLE, 0.7f);
        } else {
            p->surfacePos = v3_add(p->surfacePos, delta);
            p->center = v3_add(p->center, delta);
            p->cluster = map_point_cluster(v3_add(p->surfacePos, v3_mul(p->normal, 12.0f)));
        }
    }
}

void portal_on_entity_disabled(int entIdx) {
    if (entIdx < 0) return;
    for (int i = 0; i < 2; i++) {
        if (g_portals[i].active && g_portals[i].attachedEnt == entIdx) {
            g_portals[i].active = false;
            g_portals[i].attachedEnt = -1;
            if (g_lastFiredPortal == i) g_lastFiredPortal = g_portals[1 - i].active ? (1 - i) : -1;
            sound_play(SND_PORTAL_FIZZLE, 0.7f);
        }
    }
}

static void build_portal_basis(Vec3 normal, float playerYawDeg, Vec3* outRight, Vec3* outUp) {
    normal = v3_norm(normal);
    Vec3 up;
    if (fabsf(normal.z) < 0.92f) {
        // Wall or sloped surface (incl. 45/60-deg panels like flippy_brush!): keep portal upright
        up = v3(0, 0, 1);
        Vec3 right = v3_norm(v3_cross(up, normal));
        up = v3_norm(v3_cross(normal, right));
        *outRight = right;
        *outUp = up;
    } else {
        // Floor or ceiling: orient top of portal along player's facing direction
        float sy = sinf(playerYawDeg * P3_DEG2RAD), cy = cosf(playerYawDeg * P3_DEG2RAD);
        up = v3(cy, sy, 0);
        if (normal.z < 0) up = v3_neg(up);
        Vec3 right = v3_norm(v3_cross(up, normal));
        up = v3_norm(v3_cross(normal, right));
        *outRight = right;
        *outUp = up;
    }
}

static bool surface_is_portalable(const TraceResult* tr, Vec3 pos) {
    if (tr->fraction >= 1.0f) return false;
    if (tr->hitEnt < -1) return false;
    if (tr->hitEnt >= 0) {
        // Don't place on moving doors/props unless explicitly a solid static brush
        if (!entity_brush_portalable(tr->hitEnt)) return false;
    }
    if (tr->hitMat < 0 || tr->hitMat >= g_map.numMats) return false;
    uint32_t fl = g_map.mats[tr->hitMat].flags;
    if (fl & (MAT_NOPORTAL | MAT_GLASS | MAT_WATER | MAT_FIZZLER | MAT_SKY | MAT_TRANSLUCENT | MAT_NODRAW)) {
        return false;
    }
    if (entity_in_noportal_volume(pos)) return false;
    return true;
}

static void trace_portal_surface(Vec3 start, Vec3 end, TraceResult* outTr, int* outBackingEnt) {
    // MASK_SHOT_PORTAL ignores CONTENTS_GRATE so portals shoot cleanly through metal grates / chainlink nets!
    TraceResult tr = map_trace_ray(start, end, MASK_SHOT_PORTAL);
    int backingEnt = tr.hitEnt;
    // Valve Portal 1 places thin static TOOLS/TOOLSNODRAW world brushes (e.g. Chamber 12 BR 751!) directly
    // in front of open 45-degree rotating func_brush panels so portals land on static world geometry.
    // When a portal ray hits a world MAT_NODRAW brush (without NOPORTAL/SKY/GLASS/WATER/FIZZLER),
    // probe immediately behind it for a visible, portalable func_brush with matching normal!
    if (tr.fraction < 1.0f && !tr.startSolid && tr.hitEnt == -1 &&
        tr.hitMat >= 0 && tr.hitMat < g_map.numMats) {
        uint32_t fl = g_map.mats[tr.hitMat].flags;
        if ((fl & MAT_NODRAW) &&
            !(fl & (MAT_NOPORTAL | MAT_SKY | MAT_GLASS | MAT_WATER | MAT_FIZZLER | MAT_TRANSLUCENT))) {
            Vec3 n = v3_norm(tr.normal);
            Vec3 pFront = v3_add(tr.endpos, v3_mul(n, 2.0f));
            Vec3 pBack  = v3_sub(tr.endpos, v3_mul(n, 14.0f));
            TraceResult sub;
            memset(&sub, 0, sizeof(sub));
            sub.fraction = 1.0f;
            sub.endpos = pBack;
            sub.hitMat = -1;
            sub.hitBrush = -1;
            sub.hitEnt = -1;
            entity_trace_brushes(pFront, pBack, v3(0, 0, 0), MASK_SHOT_PORTAL, false, &sub);
            if (sub.fraction < 1.0f && !sub.startSolid && sub.hitEnt >= 0 &&
                entity_brush_portalable(sub.hitEnt) &&
                v3_dot(sub.normal, n) > 0.90f) {
                bool subOk = true;
                if (sub.hitMat >= 0 && sub.hitMat < g_map.numMats) {
                    uint32_t sfl = g_map.mats[sub.hitMat].flags;
                    if (sfl & (MAT_NOPORTAL | MAT_GLASS | MAT_WATER | MAT_FIZZLER | MAT_SKY | MAT_TRANSLUCENT | MAT_NODRAW)) {
                        subOk = false;
                    }
                }
                if (subOk) {
                    tr.hitMat = sub.hitMat;
                    backingEnt = sub.hitEnt;
                }
            }
        }
    }
    *outTr = tr;
    if (outBackingEnt) *outBackingEnt = backingEnt;
}

static bool portal_fits_at(Vec3 surfacePos, Vec3 normal, Vec3 right, Vec3 up, int selfId) {
    // Check 4 perimeter points sit on a portalable surface with matching normal and clear space in front
    // For tilted panels (e.g. 45/60-deg panels in Ch 12/18/E1), use a slightly tighter probe radius
    // so valid shots near panel borders aren't rejected.
    bool isTilted = (fabsf(normal.z) > 0.15f && fabsf(normal.z) < 0.92f);
    float probeScale = isTilted ? 0.65f : 0.75f;
    const float offs[4][2] = {
        { PORTAL_HALF_W * probeScale, 0 },
        { -PORTAL_HALF_W * probeScale, 0 },
        { 0, PORTAL_HALF_H * probeScale },
        { 0, -PORTAL_HALF_H * probeScale },
    };
    for (int i = 0; i < 4; i++) {
        Vec3 pt = v3_add(surfacePos, v3_add(v3_mul(right, offs[i][0]), v3_mul(up, offs[i][1])));
        Vec3 front = v3_add(pt, v3_mul(normal, 6.0f));
        Vec3 back  = v3_sub(pt, v3_mul(normal, 8.0f));
        TraceResult tr;
        trace_portal_surface(front, back, &tr, NULL);
        if (tr.fraction >= 1.0f || tr.startSolid) return false;
        if (v3_dot(tr.normal, normal) < 0.92f) return false;
        if (!surface_is_portalable(&tr, tr.endpos)) return false;
    }
    // Check overlap with the other portal
    int other = 1 - selfId;
    if (g_portals[other].active && v3_dot(g_portals[other].normal, normal) > 0.85f) {
        Vec3 diff = v3_sub(surfacePos, g_portals[other].surfacePos);
        if (fabsf(v3_dot(diff, normal)) < 16.0f) {
            float du = fabsf(v3_dot(diff, right));
            float dv = fabsf(v3_dot(diff, up));
            if (du < PORTAL_HALF_W * 1.85f && dv < PORTAL_HALF_H * 1.85f) return false;
        }
    }
    return true;
}

bool portal_aim_is_portalable(Vec3 eye, Vec3 dir) {
    Vec3 end = v3_add(eye, v3_mul(dir, 4096.0f));
    TraceResult tr;
    trace_portal_surface(eye, end, &tr, NULL);
    if (!surface_is_portalable(&tr, tr.endpos)) return false;
    if (entity_ray_hits_fizzler(eye, tr.endpos)) return false;
    return true;
}

bool portal_fire(int id, Vec3 eye, Vec3 dir, float playerYawDeg) {
    if (id < 0 || id > 1) return false;
    sound_play(id == 0 ? SND_PORTAL_BLUE : SND_PORTAL_ORANGE, 0.85f);

    Vec3 end = v3_add(eye, v3_mul(dir, 4096.0f));
    TraceResult tr;
    int hitBackingEnt = -1;
    trace_portal_surface(eye, end, &tr, &hitBackingEnt);
    if (!surface_is_portalable(&tr, tr.endpos)) {
        sound_play(SND_PORTAL_INVALID, 0.7f);
        return false;
    }

    // Check fizzler blocking shot
    if (entity_ray_hits_fizzler(eye, tr.endpos)) {
        sound_play(SND_PORTAL_INVALID, 0.7f);
        return false;
    }

    Vec3 normal = v3_norm(tr.normal);
    Vec3 right, up;
    build_portal_basis(normal, playerYawDeg, &right, &up);

    // Try exact hit position first, then bumper nudges along right/up (handles all edges/corners of 128x128 dynamic & tilted panels!)
    Vec3 surf = tr.endpos;
    bool ok = portal_fits_at(surf, normal, right, up, id);
    if (!ok) {
        const float nudges[16][2] = {
            {0, 20}, {0, -20}, {16, 0}, {-16, 0},
            {0, 36}, {0, -36}, {36, 0}, {-36, 0},
            {24, 24}, {-24, 24}, {24, -24}, {-24, -24},
            {24, -36}, {-24, -36}, {0, 44}, {0, -44}
        };
        for (int n = 0; n < 16; n++) {
            Vec3 cand = v3_add(tr.endpos, v3_add(v3_mul(right, nudges[n][0]), v3_mul(up, nudges[n][1])));
            if (portal_fits_at(cand, normal, right, up, id)) {
                surf = cand;
                ok = true;
                break;
            }
        }
    }
    if (!ok) {
        sound_play(SND_PORTAL_INVALID, 0.7f);
        return false;
    }

    // Re-probe snapped center so attachedEnt matches the exact brush (or backing func_brush behind NODRAW) under the nudged portal
    TraceResult snapTr;
    int snapBackingEnt = -1;
    trace_portal_surface(v3_add(surf, v3_mul(normal, 6.0f)), v3_sub(surf, v3_mul(normal, 8.0f)), &snapTr, &snapBackingEnt);

    Portal* p = &g_portals[id];
    p->active = true;
    p->surfacePos = surf;
    p->normal = normal;
    p->right = right;
    p->up = up;
    p->center = v3_add(surf, v3_mul(normal, 1.0f));
    p->cluster = map_point_cluster(v3_add(surf, v3_mul(normal, 12.0f)));
    p->attachedEnt = (snapTr.fraction < 1.0f) ? snapBackingEnt : hitBackingEnt;
    p->openAnim = 0.05f;
    g_lastFiredPortal = id;
    entity_wake_near(surf, 140.0f);
    sound_play(SND_PORTAL_OPEN, 0.75f);
    return true;
}

void portal_place_direct(int id, Vec3 pos, float pitchDeg, float yawDeg, float rollDeg) {
    if (id < 0 || id > 1) return;
    Vec3 fwd, right, up;
    angles_to_basis(pitchDeg, yawDeg, rollDeg, &fwd, &right, &up);
    // In Portal 1, prop_portal's +X (forward) is normally the outward normal,
    // EXCEPT a few map portals (like portal_blue_2 in testchmb_a_00!) have misaligned Hammer angles
    // and rely on Source snapping the portal to the actual solid wall at pos.
    Vec3 normal = v3_norm(fwd);
    Vec3 surfPos = pos;

    TraceResult chk = map_trace_ray(v3_add(pos, v3_mul(normal, 12.0f)), v3_sub(pos, v3_mul(normal, 12.0f)), MASK_SOLID);
    if (chk.fraction >= 1.0f || chk.startSolid || v3_dot(chk.normal, normal) < 0.7f) {
        // Probe all 6 cardinal directions to snap cleanly onto the actual wall/floor at pos!
        const Vec3 dirs[6] = {
            { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 }
        };
        float bestDist = 1e9f;
        for (int d = 0; d < 6; d++) {
            Vec3 dn = dirs[d];
            TraceResult tr = map_trace_ray(v3_add(pos, v3_mul(dn, 16.0f)), v3_sub(pos, v3_mul(dn, 16.0f)), MASK_SOLID);
            if (tr.fraction < 1.0f && !tr.startSolid && v3_dot(tr.normal, dn) > 0.75f) {
                float dist = v3_dist(tr.endpos, pos);
                if (dist < bestDist && dist < 12.0f) {
                    bestDist = dist;
                    normal = v3_norm(tr.normal);
                    surfPos = tr.endpos;
                }
            }
        }
        // Rebuild upright right/up basis for the snapped wall normal
        build_portal_basis(normal, yawDeg, &right, &up);
    } else {
        // Snap flush onto the exact wall surface so the portal disk is never recessed behind the brush!
        surfPos = chk.endpos;
        normal = v3_norm(chk.normal);
    }

    Vec3 pr = v3_norm(v3_cross(up, normal));
    Vec3 pu = v3_norm(v3_cross(normal, pr));
    Portal* p = &g_portals[id];
    p->active = true;
    p->surfacePos = surfPos;
    p->normal = normal;
    p->right = pr;
    p->up = pu;
    p->center = v3_add(surfPos, v3_mul(normal, 1.6f));
    p->cluster = map_point_cluster(v3_add(surfPos, v3_mul(normal, 14.0f)));
    p->attachedEnt = -1;
    p->openAnim = 1.0f;
}

Vec3 portal_transform_point(int inIdx, Vec3 p) {
    const Portal* a = &g_portals[inIdx];
    const Portal* b = &g_portals[1 - inIdx];
    Vec3 rel = v3_sub(p, a->center);
    float u = v3_dot(rel, a->right);
    float v = v3_dot(rel, a->up);
    float n = v3_dot(rel, a->normal);
    return v3_add(b->center,
           v3_add(v3_mul(b->right, -u),
           v3_add(v3_mul(b->up, v),
                  v3_mul(b->normal, -n))));
}

Vec3 portal_transform_dir(int inIdx, Vec3 d) {
    const Portal* a = &g_portals[inIdx];
    const Portal* b = &g_portals[1 - inIdx];
    float u = v3_dot(d, a->right);
    float v = v3_dot(d, a->up);
    float n = v3_dot(d, a->normal);
    return v3_add(v3_mul(b->right, -u),
           v3_add(v3_mul(b->up, v),
                  v3_mul(b->normal, -n)));
}

static bool point_within_portal_oval(const Portal* p, Vec3 pos, float padW, float padH) {
    Vec3 rel = v3_sub(pos, p->center);
    float u = v3_dot(rel, p->right);
    float v = v3_dot(rel, p->up);
    float rw = PORTAL_HALF_W + padW;
    float rh = PORTAL_HALF_H + padH;
    return (u * u) / (rw * rw) + (v * v) / (rh * rh) <= 1.0f;
}

bool portal_should_carve_hit(Vec3 hitPos, Vec3 hitNormal, Vec3 halfExt) {
    if (!portal_both_active()) return false;
    for (int i = 0; i < 2; i++) {
        const Portal* p = &g_portals[i];
        if (!p->active) continue;
        bool isTilted = (fabsf(p->normal.z) > 0.15f && fabsf(p->normal.z) < 0.92f);
        float minDot = isTilted ? 0.55f : 0.7f;
        // Normal aligns with portal wall/floor/tilted normal
        if (v3_dot(hitNormal, p->normal) < minDot) continue;
        float dist = v3_dot(v3_sub(hitPos, p->surfacePos), p->normal);
        float maxExt = fabsf(p->normal.x) * halfExt.x + fabsf(p->normal.y) * halfExt.y + fabsf(p->normal.z) * halfExt.z;
        if (dist > maxExt + 20.0f || dist < -52.0f) continue;
        if (point_within_portal_oval(p, hitPos, isTilted ? 8.0f : 6.0f, isTilted ? 10.0f : 6.0f)) return true;
    }
    return false;
}

bool portal_brush_is_carved(int brushIdx, Vec3 pos, Vec3 halfExt, Vec3 brushOffset) {
    if (!portal_both_active()) return false;
    if (brushIdx < 0 || brushIdx >= g_map.numBrushes) return false;
    const P3Brush* br = &g_map.brushes[brushIdx];
    for (int i = 0; i < 2; i++) {
        const Portal* p = &g_portals[i];
        if (!p->active) continue;
        float dist = v3_dot(v3_sub(pos, p->surfacePos), p->normal);
        float maxExt = fabsf(p->normal.x) * halfExt.x + fabsf(p->normal.y) * halfExt.y + fabsf(p->normal.z) * halfExt.z;
        if (dist > maxExt + 16.0f || dist < -52.0f) continue;
        if (!point_within_portal_oval(p, pos, 4.0f, 4.0f)) continue;
        // CRITICAL: Only carve this brush if it actually has a side parallel to THIS portal's plane!
        // Never carve perpendicular floor/ceiling/side brushes adjacent to a wall portal!
        // For floor/ceiling/sloped portals, carve up to 44 units beneath surfacePos so tall players' feet never snag on sub-floors/backing wedges!
        float maxBackDepth = (fabsf(p->normal.z) > 0.45f) ? 44.0f : 20.0f;
        Vec3 localSurf = v3_sub(p->surfacePos, brushOffset);
        for (int s = 0; s < br->numSides; s++) {
            int si = br->firstSide + s;
            if (si < 0 || si >= g_map.numBrushSides) continue;
            const P3Plane* pl = &g_map.planes[g_map.brushSides[si].plane];
            Vec3 pn = v3(pl->nx, pl->ny, pl->nz);
            if (v3_dot(pn, p->normal) > 0.85f) {
                float pd = v3_dot(pn, localSurf) - pl->d;
                if (pd >= -6.0f && pd <= maxBackDepth) return true;
            }
        }
    }
    return false;
}

bool portal_rotated_ent_is_carved(int entIdx, Vec3 pos, Vec3 halfExt, Vec3 worldNorm) {
    if (!portal_both_active()) return false;
    for (int i = 0; i < 2; i++) {
        const Portal* p = &g_portals[i];
        if (!p->active) continue;
        bool isTilted = (fabsf(p->normal.z) > 0.15f && fabsf(p->normal.z) < 0.92f);
        float dist = v3_dot(v3_sub(pos, p->surfacePos), p->normal);
        float maxExt = fabsf(p->normal.x) * halfExt.x + fabsf(p->normal.y) * halfExt.y + fabsf(p->normal.z) * halfExt.z;
        if (dist > maxExt + 16.0f || dist < -52.0f) continue;
        if (!point_within_portal_oval(p, pos, isTilted ? 8.0f : 6.0f, isTilted ? 10.0f : 6.0f)) continue;
        if (p->attachedEnt == entIdx || v3_dot(worldNorm, p->normal) > (isTilted ? 0.55f : 0.7f)) return true;
    }
    return false;
}

bool portal_check_teleport(Vec3 prevPos, Vec3* pos, Vec3* vel, float* pitchDeg, float* yawDeg, bool isPlayer) {
    if (!portal_both_active()) return false;

    for (int i = 0; i < 2; i++) {
        const Portal* a = &g_portals[i];
        const Portal* b = &g_portals[1 - i];
        if (!a->active || !b->active) continue;

        float dPrev = v3_dot(v3_sub(prevPos, a->center), a->normal);
        float dCurr = v3_dot(v3_sub(*pos, a->center), a->normal);
        float vInto = v3_dot(*vel, a->normal);

        bool crossed = false;
        if (isPlayer && a->normal.z > 0.45f) {
            // Floor or upward-tilted (e.g. 45/60-deg) portal: account for player height projection onto normal
            float enterD = (a->normal.z > 0.92f) ? 22.0f : (10.0f + 14.0f * a->normal.z);
            crossed = (dCurr < enterD && dCurr > -44.0f && vInto < -5.0f) ||
                      (dPrev >= enterD - 10.0f && dCurr < enterD + 2.0f && vInto <= 5.0f) ||
                      (a->normal.z > 0.92f && dCurr < 16.0f && dCurr > -44.0f);
        } else if (isPlayer && a->normal.z < -0.45f) {
            // Ceiling or downward-tilted portal: trigger once player's head enters the opening
            crossed = (dCurr < 24.0f && dCurr > -44.0f && vInto < -5.0f);
        } else if (isPlayer) {
            // Wall portal: generous entry threshold so backing brushes never block teleportation
            crossed = (dPrev >= -4.0f && dCurr < 6.0f && vInto < 5.0f) ||
                      (dCurr < 4.0f && dCurr > -36.0f && vInto < -5.0f);
        } else {
            // Physics cubes / energy objects
            crossed = (dPrev >= -4.0f && dCurr < 4.0f && vInto < 5.0f) ||
                      (dCurr < 0.0f && dCurr > -32.0f && vInto < -10.0f);
        }
        if (!crossed) continue;

        if (!point_within_portal_oval(a, *pos, isPlayer ? 6.0f : 6.0f, isPlayer ? 8.0f : 6.0f)) continue;

        // Transform position and push safely clear of exit surface (exact AABB projection works for ALL tilt angles!)
        Vec3 newPos = portal_transform_point(i, *pos);
        // On high-speed player flings (e.g. Ch 18 45-deg panel chain), gently center horizontal exit offset onto b->center
        if (isPlayer && -vInto > 280.0f) {
            float cAlign = clampf((-vInto - 280.0f) / 180.0f, 0.0f, 1.0f);
            Vec3 relB = v3_sub(newPos, b->center);
            float uOff = v3_dot(relB, b->right);
            newPos = v3_sub(newPos, v3_mul(b->right, uOff * cAlign));
        }
        float outDist = v3_dot(v3_sub(newPos, b->center), b->normal);
        float exitExt = fabsf(b->normal.x) * 15.0f + fabsf(b->normal.y) * 15.0f + fabsf(b->normal.z) * 34.0f;
        float objExt  = (fabsf(b->normal.x) + fabsf(b->normal.y) + fabsf(b->normal.z)) * 16.0f;
        float minOut  = isPlayer ? (exitExt + 10.0f) : (objExt + 6.0f);
        if (outDist < minOut) {
            newPos = v3_add(newPos, v3_mul(b->normal, minOut - outDist));
        }

        // Ensure teleported player never spawns overlapping the ramp, floor, or ceiling next to exit portal B!
        if (isPlayer) {
            Vec3 pExt = v3(15.0f, 15.0f, 34.0f);
            TraceResult chk = map_trace_box(newPos, newPos, pExt, MASK_PLAYERSOLID, false);
            if (chk.startSolid) {
                // First try pushing slightly further along b->normal so tilted-portal flings never drop onto the ramp!
                Vec3 pushed = v3_add(b->center, v3_mul(b->normal, minOut + 12.0f));
                TraceResult chkPush = map_trace_box(pushed, pushed, pExt, MASK_PLAYERSOLID, false);
                if (!chkPush.startSolid) {
                    newPos = pushed;
                } else {
                    // Fallback: probe downward from slightly higher in front of exit portal B to find clear floor height
                    Vec3 safeTop = v3_add(b->center, v3_mul(b->normal, minOut + 4.0f));
                    safeTop.z += 26.0f;
                    TraceResult down = map_trace_box(safeTop, v3_sub(safeTop, v3(0, 0, 56.0f)), pExt, MASK_PLAYERSOLID, false);
                    if (!down.startSolid) {
                        newPos = down.endpos;
                        if (down.fraction < 1.0f) newPos.z += 1.0f;
                    } else {
                        newPos.z += 20.0f;
                    }
                }
            }
        }

        // Transform velocity ("speedy thing goes in, speedy thing comes out!")
        Vec3 newVel = portal_transform_dir(i, *vel);
        float speedOut = v3_dot(newVel, b->normal);
        // Only treat SAME-ELEVATION flat horizontal floor pairs as infinite loop candidates!
        // Never trigger on 45-deg (nz=0.707) or 60-deg (nz=0.866) launch panels (Ch 12/18/E1/E2) or multi-tier flings!
        bool flatFloorLoop = (a->normal.z > 0.92f && b->normal.z > 0.92f &&
                              fabsf(b->surfacePos.z - a->surfacePos.z) < 48.0f);
        // Compensate for early floor-portal entry height (dCurr > 0) on fast flings to non-horizontal
        // panels (Ch 10/12/18/E1/E2 angled panel chains) — never add phantom energy in flat floor loops!
        if (isPlayer && !flatFloorLoop && a->normal.z > 0.7f && b->normal.z < 0.92f && vInto < -320.0f && dCurr > 1.0f) {
            float fullSpd = sqrtf(vInto * vInto + 2.0f * 600.0f * dCurr);
            if (fullSpd > speedOut) {
                newVel = v3_add(newVel, v3_mul(b->normal, fullSpd - speedOut));
                speedOut = fullSpd;
            }
        }
        // Portal 1 fling funneling / straightening: on fast player flings, damp oblique entry skew
        // and channel kinetic energy straight along exit portal normal b->normal (Ch 18 & E1 angled jumps!)
        if (isPlayer && !flatFloorLoop && speedOut > 260.0f) {
            float totalSpd = v3_len(newVel);
            float maxAlign = (b->normal.z <= 0.92f) ? 1.0f : 0.75f;
            float align = clampf((speedOut - 260.0f) / 160.0f, 0.0f, 1.0f) * maxAlign;
            float keep = 1.0f - align;
            float tRight = v3_dot(newVel, b->right) * keep;
            float tUp    = v3_dot(newVel, b->up) * keep;
            float tang2  = tRight * tRight + tUp * tUp;
            float normSpd = (totalSpd * totalSpd > tang2) ? sqrtf(totalSpd * totalSpd - tang2) : speedOut;
            newVel = v3_add(v3_mul(b->normal, normSpd),
                     v3_add(v3_mul(b->right, tRight), v3_mul(b->up, tUp)));
            speedOut = normSpd;
        }
        // Preserve real momentum on flat floor-to-floor loops (ZERO phantom energy gain: subtract portal-exit offset
        // potential energy 2*g*dh + strict damping cap!)
        if (isPlayer && !flatFloorLoop && b->normal.z > 0.5f && speedOut < 200.0f && speedOut > 120.0f) {
            newVel = v3_add(newVel, v3_mul(b->normal, 200.0f - speedOut));
        } else if (isPlayer && speedOut < 80.0f && !flatFloorLoop) {
            newVel = v3_add(newVel, v3_mul(b->normal, 80.0f - speedOut));
        } else if (!isPlayer && b->normal.z > 0.5f && speedOut < 80.0f && !flatFloorLoop) {
            newVel = v3_add(newVel, v3_mul(b->normal, 80.0f - speedOut));
        }
        if (isPlayer && flatFloorLoop) {
            float dh = clampf(newPos.z - pos->z, 0.0f, 44.0f);
            if (dh > 0.0f && newVel.z > 0.0f) {
                float vz2 = newVel.z * newVel.z - 2.0f * 600.0f * dh;
                newVel.z = (vz2 > 0.0f) ? sqrtf(vz2) : 0.0f;
            }
            float capSpd = v3_len(*vel) * 0.92f;
            float outSpd = v3_len(newVel);
            if (outSpd > capSpd && outSpd > 1.0f) {
                newVel = v3_mul(newVel, capSpd / outSpd);
            }
            if (newVel.z < 45.0f) newVel.z = 45.0f; // minimal clearance hop only (strictly cannot loop infinitely higher!)
        }

        // Clamp extreme terminal velocity
        float spd = v3_len(newVel);
        if (spd > 1250.0f) newVel = v3_mul(newVel, 1250.0f / spd);

        *pos = newPos;
        *vel = newVel;

        if (isPlayer && pitchDeg && yawDeg) {
            Vec3 fwd;
            angles_to_basis(*pitchDeg, *yawDeg, 0.0f, &fwd, NULL, NULL);
            Vec3 newFwd = portal_transform_dir(i, fwd);
            basis_to_angles(newFwd, pitchDeg, yawDeg);
            *pitchDeg = clampf(*pitchDeg, -88.0f, 88.0f);
            sound_play(SND_PORTAL_ENTER, 0.8f);
            sound_play(SND_PORTAL_EXIT, 0.8f);
        }
        g_lastTeleportPortal = i;
        return true;
    }
    return false;
}

bool portal_point_near_any(Vec3 p, float radius) {
    if (!portal_both_active()) return false;
    for (int i = 0; i < 2; i++) {
        if (!g_portals[i].active) continue;
        float dn = fabsf(v3_dot(v3_sub(p, g_portals[i].center), g_portals[i].normal));
        if (dn <= radius && point_within_portal_oval(&g_portals[i], p, radius * 0.5f, radius * 0.5f)) {
            return true;
        }
    }
    return false;
}

bool portal_ray_enter(Vec3 eye, Vec3 dir, float maxDist, int* outInIdx, Vec3* outExitEye, Vec3* outExitDir, float* outRemainDist) {
    if (!portal_both_active()) return false;
    float bestT = maxDist;
    int bestIdx = -1;
    for (int i = 0; i < 2; i++) {
        const Portal* a = &g_portals[i];
        if (!a->active) continue;
        float denom = v3_dot(dir, a->normal);
        if (denom >= -0.05f) continue; // must look INTO front face of portal
        float t = v3_dot(v3_sub(a->center, eye), a->normal) / denom;
        if (t <= 0.5f || t >= bestT) continue;
        Vec3 hit = v3_add(eye, v3_mul(dir, t));
        if (!point_within_portal_oval(a, hit, 2.0f, 2.0f)) continue;
        // Make sure no solid wall blocks the ray before reaching the portal
        TraceResult tr = map_trace_ray(eye, v3_add(eye, v3_mul(dir, t - 2.0f)), MASK_SOLID);
        if (tr.fraction < 0.98f) continue;
        bestT = t;
        bestIdx = i;
    }
    if (bestIdx < 0) return false;
    Vec3 hit = v3_add(eye, v3_mul(dir, bestT));
    if (outInIdx) *outInIdx = bestIdx;
    if (outExitEye) *outExitEye = v3_add(portal_transform_point(bestIdx, hit), v3_mul(g_portals[1 - bestIdx].normal, 2.0f));
    if (outExitDir) *outExitDir = v3_norm(portal_transform_dir(bestIdx, dir));
    if (outRemainDist) *outRemainDist = maxDist - bestT;
    return true;
}
