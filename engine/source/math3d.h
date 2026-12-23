#pragma once
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <citro3d.h>

#define P3_PI 3.14159265358979323846f
#define P3_DEG2RAD (P3_PI / 180.0f)
#define P3_RAD2DEG (180.0f / P3_PI)

typedef struct { float x, y, z; } Vec3;

static inline Vec3 v3(float x, float y, float z) { return (Vec3){x, y, z}; }
static inline Vec3 v3_add(Vec3 a, Vec3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline Vec3 v3_sub(Vec3 a, Vec3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline Vec3 v3_mul(Vec3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
static inline Vec3 v3_mad(Vec3 a, Vec3 b, float s) { return v3(a.x + b.x * s, a.y + b.y * s, a.z + b.z * s); }
static inline Vec3 v3_neg(Vec3 a) { return v3(-a.x, -a.y, -a.z); }
static inline float v3_dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline Vec3 v3_cross(Vec3 a, Vec3 b) {
    return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static inline float v3_len2(Vec3 a) { return v3_dot(a, a); }
static inline float v3_len(Vec3 a) { return sqrtf(v3_len2(a)); }
static inline float v3_dist(Vec3 a, Vec3 b) { return v3_len(v3_sub(a, b)); }
static inline Vec3 v3_norm(Vec3 a) {
    float l = v3_len(a);
    return l > 1e-6f ? v3_mul(a, 1.0f / l) : v3(0, 0, 1);
}
static inline Vec3 v3_min(Vec3 a, Vec3 b) {
    return v3(a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y, a.z < b.z ? a.z : b.z);
}
static inline Vec3 v3_max(Vec3 a, Vec3 b) {
    return v3(a.x > b.x ? a.x : b.x, a.y > b.y ? a.y : b.y, a.z > b.z ? a.z : b.z);
}
static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Source Engine angles: pitch (deg, + = look down), yaw (deg, + = CCW around Z from +X), roll (deg)
static inline void angles_to_basis(float pitchDeg, float yawDeg, float rollDeg, Vec3* fwd, Vec3* right, Vec3* up) {
    float sp = sinf(pitchDeg * P3_DEG2RAD), cp = cosf(pitchDeg * P3_DEG2RAD);
    float sy = sinf(yawDeg * P3_DEG2RAD),   cy = cosf(yawDeg * P3_DEG2RAD);
    float sr = sinf(rollDeg * P3_DEG2RAD),  cr = cosf(rollDeg * P3_DEG2RAD);
    if (fwd)   *fwd   = v3(cp * cy, cp * sy, -sp);
    if (right) *right = v3(-sr * sp * cy + cr * sy, -sr * sp * sy - cr * cy, -sr * cp);
    if (up)    *up    = v3(cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp);
}

static inline void basis_to_angles(Vec3 fwd, float* pitchDeg, float* yawDeg) {
    float horiz = sqrtf(fwd.x * fwd.x + fwd.y * fwd.y);
    if (pitchDeg) *pitchDeg = atan2f(-fwd.z, horiz) * P3_RAD2DEG;
    if (yawDeg)   *yawDeg   = atan2f(fwd.y, fwd.x) * P3_RAD2DEG;
}

// Build OpenGL-style right-handed View Matrix from Z-up Source basis (right, up, -fwd)
static inline void mtx_view_from_basis(C3D_Mtx* out, Vec3 eye, Vec3 fwd, Vec3 right, Vec3 up) {
    Mtx_Zeros(out);
    out->r[0].x = right.x; out->r[0].y = right.y; out->r[0].z = right.z; out->r[0].w = -v3_dot(right, eye);
    out->r[1].x = up.x;    out->r[1].y = up.y;    out->r[1].z = up.z;    out->r[1].w = -v3_dot(up, eye);
    out->r[2].x = -fwd.x;  out->r[2].y = -fwd.y;  out->r[2].z = -fwd.z;  out->r[2].w =  v3_dot(fwd, eye);
    out->r[3].w = 1.0f;
}

// Build Model Matrix from Source origin + angles (pitch, yaw, roll)
// Source model local axes: +X = forward, +Y = left (-right), +Z = up
static inline void mtx_model_from_source(C3D_Mtx* out, Vec3 origin, float pitchDeg, float yawDeg, float rollDeg, float scale) {
    Vec3 fwd, right, up;
    angles_to_basis(pitchDeg, yawDeg, rollDeg, &fwd, &right, &up);
    Vec3 left = v3_neg(right);
    Mtx_Zeros(out);
    out->r[0].x = fwd.x * scale; out->r[0].y = left.x * scale; out->r[0].z = up.x * scale; out->r[0].w = origin.x;
    out->r[1].x = fwd.y * scale; out->r[1].y = left.y * scale; out->r[1].z = up.y * scale; out->r[1].w = origin.y;
    out->r[2].x = fwd.z * scale; out->r[2].y = left.z * scale; out->r[2].z = up.z * scale; out->r[2].w = origin.z;
    out->r[3].w = 1.0f;
}

// Frustum planes (6 planes: nx*x + ny*y + nz*z + d >= 0 is inside)
typedef struct { float a, b, c, d; } Plane4;
typedef struct { Plane4 p[6]; } Frustum;

static inline void frustum_from_basis(Frustum* f, Vec3 eye, Vec3 fwd, Vec3 right, Vec3 up, float fovYRad, float aspect, float zNear, float zFar) {
    float tanY = tanf(fovYRad * 0.5f);
    float tanX = tanY * aspect * 1.15f; // slight margin for stereo IOD
    // Near
    f->p[0].a = fwd.x; f->p[0].b = fwd.y; f->p[0].c = fwd.z; f->p[0].d = -(v3_dot(fwd, eye) + zNear);
    // Far
    f->p[1].a = -fwd.x; f->p[1].b = -fwd.y; f->p[1].c = -fwd.z; f->p[1].d = (v3_dot(fwd, eye) + zFar);
    // Left: n = fwd*tanX + right
    Vec3 nl = v3_norm(v3_add(v3_mul(fwd, tanX), right));
    f->p[2].a = nl.x; f->p[2].b = nl.y; f->p[2].c = nl.z; f->p[2].d = -v3_dot(nl, eye);
    // Right: n = fwd*tanX - right
    Vec3 nr = v3_norm(v3_sub(v3_mul(fwd, tanX), right));
    f->p[3].a = nr.x; f->p[3].b = nr.y; f->p[3].c = nr.z; f->p[3].d = -v3_dot(nr, eye);
    // Bottom: n = fwd*tanY + up
    Vec3 nb = v3_norm(v3_add(v3_mul(fwd, tanY), up));
    f->p[4].a = nb.x; f->p[4].b = nb.y; f->p[4].c = nb.z; f->p[4].d = -v3_dot(nb, eye);
    // Top: n = fwd*tanY - up
    Vec3 nt = v3_norm(v3_sub(v3_mul(fwd, tanY), up));
    f->p[5].a = nt.x; f->p[5].b = nt.y; f->p[5].c = nt.z; f->p[5].d = -v3_dot(nt, eye);
}

static inline bool frustum_test_aabb(const Frustum* f, Vec3 mn, Vec3 mx) {
    for (int i = 0; i < 6; i++) {
        float px = f->p[i].a >= 0 ? mx.x : mn.x;
        float py = f->p[i].b >= 0 ? mx.y : mn.y;
        float pz = f->p[i].c >= 0 ? mx.z : mn.z;
        if (f->p[i].a * px + f->p[i].b * py + f->p[i].c * pz + f->p[i].d < 0.0f) return false;
    }
    return true;
}
