// ===========================================================================
// Wandering Blade - native 3D single-player wuxia game (Win32 + Direct3D 11).
//
// Why a standalone renderer: ZEngine's DX12 minimal path and Vulkan RP2 /
// CombineUI chain both present an empty backbuffer in this checkout (verified
// with a user screenshot and the engine's own "Tonemap output is lost" log).
// This binary keeps the game rules, level layout and English naming, but owns a
// minimal, fully working 3D pipeline so the picture is guaranteed to appear.
//
// Usage: WanderingBlade.exe [--frames N] [--capture out.bmp]
//   --frames N   quit after N rendered frames (unattended verification)
//   --capture F   read back the first presented backbuffer into a BMP (GPU proof)
//
// Controls: WASD move, SHIFT sprint, 1/2/3 HARD/SOFT/ODD stance,
//           SPACE strike, Q gather qi.
// ===========================================================================

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#define TINYOBJLOADER_IMPLEMENTATION
#include "thirdparty/tiny_obj_loader.h"
#define STB_IMAGE_IMPLEMENTATION
#include "thirdparty/stb_image.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "shell32.lib")

namespace
{
constexpr int kWidth = 1280;
constexpr int kHeight = 720;

struct Vec3 { float x, y, z; };
struct Color { float r, g, b, a; };
struct Vertex { float x, y, z; float r, g, b, a; };
struct Mat4 { float m[4][4]; };

Vec3 Sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 Add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 Scale(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
Vec3 Cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 Norm(Vec3 a) { float l = std::sqrt(Dot(a, a)); return l > 1e-6f ? Scale(a, 1.0f / l) : Vec3{0, 0, 0}; }

// Row-vector convention (matches ZEngine Math::MakeLookAtMatrix).
Mat4 LookAt(Vec3 eye, Vec3 target, Vec3 up)
{
    Vec3 f = Norm(Sub(target, eye)), s = Norm(Cross(f, up)), u = Cross(s, f);
    Mat4 r{};
    r.m[0][0] = s.x; r.m[0][1] = s.y; r.m[0][2] = s.z; r.m[0][3] = -Dot(s, eye);
    r.m[1][0] = u.x; r.m[1][1] = u.y; r.m[1][2] = u.z; r.m[1][3] = -Dot(u, eye);
    r.m[2][0] = -f.x; r.m[2][1] = -f.y; r.m[2][2] = -f.z; r.m[2][3] = Dot(f, eye);
    r.m[3][3] = 1.0f;
    return r;
}

Mat4 Perspective(float fovx_deg, float aspect, float zn, float zf)
{
    float fovx = fovx_deg * 3.14159265f / 180.0f;
    float t = std::tan(fovx * 0.5f);
    Mat4 r{};
    r.m[0][0] = 1.0f / (aspect * t);
    r.m[1][1] = 1.0f / t;
    r.m[2][2] = zf / (zn - zf);
    r.m[2][3] = -(zf * zn) / (zf - zn);
    r.m[3][2] = -1.0f;
    return r;
}

Mat4 ScreenSpace()
{
    Mat4 r{};
    r.m[0][0] = 2.0f / kWidth; r.m[0][3] = -1.0f;
    r.m[1][1] = -2.0f / kHeight; r.m[1][3] = 1.0f;
    r.m[2][2] = 1.0f; r.m[3][3] = 1.0f;
    return r;
}

Mat4 Mul(const Mat4& a, const Mat4& b)
{
    Mat4 r{};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            for (int k = 0; k < 4; ++k) r.m[i][j] += a.m[i][k] * b.m[k][j];
    return r;
}

Mat4 Transpose(const Mat4& a)
{
    Mat4 r{};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) r.m[i][j] = a.m[j][i];
    return r;
}

Color Shade(Color c, float k) { return {c.r * k, c.g * k, c.b * k, c.a}; }

std::vector<Vertex> g_verts;
std::vector<Vertex> g_hud;
std::vector<Vertex> g_sky;
std::vector<Vertex>* g_target = &g_verts;
bool g_artActive = false;

void Quad(std::vector<Vertex>& out, float x, float y, float w, float h, Color c)
{
    Vertex v[6] = {
        {x, y, 0, c.r, c.g, c.b, c.a}, {x + w, y, 0, c.r, c.g, c.b, c.a},
        {x, y + h, 0, c.r, c.g, c.b, c.a}, {x, y + h, 0, c.r, c.g, c.b, c.a},
        {x + w, y, 0, c.r, c.g, c.b, c.a}, {x + w, y + h, 0, c.r, c.g, c.b, c.a}};
    out.insert(out.end(), v, v + 6);
}

void Quad3(Vec3 a, Vec3 b, Vec3 c, Vec3 d, Color col,
           Vec3 na = {}, Vec3 nb = {}, Vec3 nc = {}, Vec3 nd = {});

// Axis-aligned box; faces go through the shared Lambert triangle path.
void Box(Vec3 center, Vec3 size, Color c)
{
    float hx = size.x * 0.5f, hy = size.y * 0.5f, hz = size.z * 0.5f;
    Vec3 p[8] = {
        {center.x - hx, center.y - hy, center.z - hz}, {center.x + hx, center.y - hy, center.z - hz},
        {center.x + hx, center.y + hy, center.z - hz}, {center.x - hx, center.y + hy, center.z - hz},
        {center.x - hx, center.y - hy, center.z + hz}, {center.x + hx, center.y - hy, center.z + hz},
        {center.x + hx, center.y + hy, center.z + hz}, {center.x - hx, center.y + hy, center.z + hz}};
    Quad3(p[0], p[3], p[2], p[1], c); Quad3(p[4], p[5], p[6], p[7], c);
    Quad3(p[0], p[4], p[5], p[1], c); Quad3(p[1], p[5], p[6], p[2], c);
    Quad3(p[2], p[6], p[7], p[3], c); Quad3(p[3], p[7], p[4], p[0], c);
}

// ---- Procedural low-poly wuxia models ------------------------------------
// Every triangle gets a Lambert term from one sun direction, so cylinders,
// cones and roofs read as 3D models instead of flat colour blocks.
Vec3 LightDir() { return Norm(Vec3{0.34f, 0.46f, 0.82f}); }

Vec3 g_modelOrigin{0, 0, 0};
float g_modelScale = 1.0f;
void Push(Vec3 p, Color c)
{
    if (g_modelScale != 1.0f) p = Add(g_modelOrigin, Scale(Sub(p, g_modelOrigin), g_modelScale));
    g_target->push_back({p.x, p.y, p.z, c.r, c.g, c.b, c.a});
}

Vec3 g_camPos{0, -10, 8};
float g_spec = 0.08f;     // per-part Blinn-Phong intensity
float g_grain = 0.0f;     // procedural micro-texture amount
float g_time = 0.0f;

// Real-time analytic shadowing: light-ray vs. occluder spheres. Static
// occluders (buildings, pagoda, mountains) are rebuilt per frame; dynamic
// characters contribute a projected ground shadow separately.
struct Occluder { Vec3 c; float r; };
std::vector<Occluder> g_occluders;
float ShadowFactor(Vec3 p, Vec3 n)
{
    if (g_occluders.empty()) return 1.0f;
    Vec3 L = LightDir();
    if (Dot(n, L) <= 0.0f) return 1.0f;
    float cover = 0.0f;
    for (const auto& o : g_occluders)
    {
        Vec3 to = Sub(o.c, p);
        float t = Dot(to, L);
        if (t <= 0.2f || t > 160.0f) continue;
        Vec3 closest = Sub(to, Scale(L, t));
        float d = std::sqrt(Dot(closest, closest));
        if (d < o.r)
        {
            float shade = (o.r - d) / o.r;
            cover = std::max(cover, std::min(1.0f, shade * 1.6f));
        }
    }
    return 1.0f - 0.62f * cover;
}

// Gouraud shading with a Blinn-Phong highlight, subtle material grain and
// distance fog. Smooth normals come from the rotational-solid generators;
// flat faces (boxes, roofs, capes) fall back to the face normal.
Color LightAt(Vec3 p, Vec3 n, Color col)
{
    Vec3 L = LightDir();
    float d = std::max(0.0f, Dot(n, L));
    Vec3 V = Norm(Sub(g_camPos, p));
    Vec3 H = Norm(Add(L, V));
    float sp = g_spec * std::pow(std::max(0.0f, Dot(n, H)), 28.0f);
    float k = (0.58f + 0.42f * d) * ShadowFactor(p, n);
    Color c{col.r * k + sp * 0.88f, col.g * k + sp * 0.94f, col.b * k + sp, 1.0f};
    if (g_grain > 0.0f)
    {
        float g = 1.0f + g_grain * 0.10f *
                  (0.5f + 0.5f * std::sin(p.x * 9.1f + p.y * 7.3f + p.z * 4.7f));
        c.r *= g; c.g *= g; c.b *= g;
    }
    float dist = std::sqrt(Dot(Sub(p, g_camPos), Sub(p, g_camPos)));
    float fog = std::min(0.45f, std::max(0.0f, (dist - 70.0f) / 180.0f));
    c.r = c.r * (1 - fog) + 0.075f * fog;
    c.g = c.g * (1 - fog) + 0.095f * fog;
    c.b = c.b * (1 - fog) + 0.125f * fog;
    return c;
}

void Tri(Vec3 a, Vec3 b, Vec3 c, Color col, Vec3 na = {}, Vec3 nb = {}, Vec3 nc = {})
{
    Vec3 f = Norm(Cross(Sub(b, a), Sub(c, a)));
    Vec3 n0 = Dot(na, na) > 0.01f ? na : f;
    Vec3 n1 = Dot(nb, nb) > 0.01f ? nb : f;
    Vec3 n2 = Dot(nc, nc) > 0.01f ? nc : f;
    Push(a, LightAt(a, n0, col)); Push(b, LightAt(b, n1, col)); Push(c, LightAt(c, n2, col));
}
void Quad3(Vec3 a, Vec3 b, Vec3 c, Vec3 d, Color col, Vec3 na, Vec3 nb, Vec3 nc, Vec3 nd)
{
    Tri(a, b, c, col, na, nb, nc);
    Tri(a, c, d, col, na, nc, nd);
}

// Rotational solids around the Z axis, now with smooth radial normals.
void Cylinder(Vec3 base, float r, float h, int seg, Color col)
{
    seg = std::max(seg, 14);
    for (int i = 0; i < seg; ++i)
    {
        float a0 = 6.2831853f * i / seg, a1 = 6.2831853f * (i + 1) / seg;
        Vec3 n0{std::cos(a0), std::sin(a0), 0}, n1{std::cos(a1), std::sin(a1), 0};
        Vec3 p0{base.x + r * n0.x, base.y + r * n0.y, base.z};
        Vec3 p1{base.x + r * n1.x, base.y + r * n1.y, base.z};
        Vec3 q0{p0.x, p0.y, base.z + h}, q1{p1.x, p1.y, base.z + h};
        Quad3(p0, p1, q1, q0, col, n0, n1, n1, n0);
        Tri({base.x, base.y, base.z + h}, q0, q1, col, {0, 0, 1}, {0, 0, 1}, {0, 0, 1});
    }
}
void Taper(Vec3 base, float r0, float r1, float h, int seg, Color col)
{
    seg = std::max(seg, 14);
    float slope = (r0 - r1) / std::max(h, 0.001f);
    for (int i = 0; i < seg; ++i)
    {
        float a0 = 6.2831853f * i / seg, a1 = 6.2831853f * (i + 1) / seg;
        Vec3 n0 = Norm(Vec3{std::cos(a0), std::sin(a0), slope});
        Vec3 n1 = Norm(Vec3{std::cos(a1), std::sin(a1), slope});
        Vec3 p0{base.x + r0 * std::cos(a0), base.y + r0 * std::sin(a0), base.z};
        Vec3 p1{base.x + r0 * std::cos(a1), base.y + r0 * std::sin(a1), base.z};
        Vec3 q0{base.x + r1 * std::cos(a0), base.y + r1 * std::sin(a0), base.z + h};
        Vec3 q1{base.x + r1 * std::cos(a1), base.y + r1 * std::sin(a1), base.z + h};
        Quad3(p0, p1, q1, q0, col, n0, n1, n1, n0);
        Tri({base.x, base.y, base.z + h}, q0, q1, col, {0, 0, 1}, {0, 0, 1}, {0, 0, 1});
    }
}
void Cone(Vec3 base, float r, float h, int seg, Color col) { Taper(base, r, 0.02f, h, seg, col); }

void Sphere(Vec3 c, float r, int lat, int lon, Color col)
{
    lat = std::max(lat, 6); lon = std::max(lon, 12);
    for (int i = 0; i < lat; ++i)
    {
        float t0 = 3.14159265f * i / lat, t1 = 3.14159265f * (i + 1) / lat;
        for (int j = 0; j < lon; ++j)
        {
            float p0 = 6.2831853f * j / lon, p1 = 6.2831853f * (j + 1) / lon;
            auto at = [&](float t, float a) { return Vec3{c.x + r * std::sin(t) * std::cos(a),
                                                          c.y + r * std::sin(t) * std::sin(a),
                                                          c.z + r * std::cos(t)}; };
            auto nn = [&](float t, float a) { return Vec3{std::sin(t) * std::cos(a),
                                                          std::sin(t) * std::sin(a), std::cos(t)}; };
            Quad3(at(t0, p0), at(t0, p1), at(t1, p1), at(t1, p0), col,
                  nn(t0, p0), nn(t0, p1), nn(t1, p1), nn(t1, p0));
        }
    }
}

// Soft contact shadow drawn as a flat dark disc on the flagstones.
void GroundShadow(Vec3 p, float radius)
{
    const Color dark{0.055f, 0.070f, 0.065f, 1};
    for (int i = 0; i < 18; ++i)
    {
        float a0 = 6.2831853f * i / 18.0f, a1 = 6.2831853f * (i + 1) / 18.0f;
        Vec3 c{p.x, p.y, p.z + 0.045f};
        Vec3 e0{p.x + radius * std::cos(a0), p.y + radius * 0.72f * std::sin(a0), p.z + 0.045f};
        Vec3 e1{p.x + radius * std::cos(a1), p.y + radius * 0.72f * std::sin(a1), p.z + 0.045f};
        Push(c, dark); Push(e0, dark); Push(e1, dark);
    }
}

// Chinese tiled roof: ridge along X, two slopes with upturned eaves.
void Roof(Vec3 c, float w, float d, float h, Color tile, Color ridge)
{
    float x0 = c.x - w * 0.5f, x1 = c.x + w * 0.5f;
    float zr = c.z + h, ze = c.z + 0.10f * h;
    Vec3 rl{x0, c.y, zr}, rr{x1, c.y, zr};
    for (int side = -1; side <= 1; side += 2)
    {
        Vec3 e0{x0, c.y + side * d * 0.5f, ze};
        Vec3 e1{x1, c.y + side * d * 0.5f, ze};
        Vec3 f0{x0 - 0.35f, c.y + side * (d * 0.5f + 0.45f), ze + 0.30f};  // upturned eave
        Vec3 f1{x1 + 0.35f, c.y + side * (d * 0.5f + 0.45f), ze + 0.30f};
        Quad3(rl, rr, e1, e0, tile);
        Quad3(e0, e1, f1, f0, Shade(tile, 0.78f));
    }
    Tri(rl, {x0, c.y - d * 0.5f, ze}, {x0, c.y + d * 0.5f, ze}, Shade(tile, 0.65f));
    Tri(rr, {x1, c.y + d * 0.5f, ze}, {x1, c.y - d * 0.5f, ze}, Shade(tile, 0.65f));
    Box({c.x, c.y, zr + 0.06f}, {w + 0.7f, 0.16f, 0.16f}, ridge);
    Cone({x0 - 0.35f, c.y, zr - 0.1f}, 0.16f, 0.45f, 6, ridge);
    Cone({x1 + 0.35f, c.y, zr - 0.1f}, 0.16f, 0.45f, 6, ridge);
}

// A thin oriented prism between two points (used for the jian blade).
void Rod(Vec3 a, Vec3 b, float w, Color col)
{
    Vec3 dir = Norm(Sub(b, a));
    Vec3 side = Norm(Cross(dir, Vec3{0, 0, 1}));
    Vec3 up = Cross(side, dir);
    Vec3 s1 = Scale(side, w * 0.5f), s2 = Scale(up, w * 0.5f);
    auto ring = [&](Vec3 q, Vec3 out[4])
    {
        out[0] = Add(Add(q, s1), s2); out[1] = Add(Sub(q, s1), s2);
        out[2] = Sub(Sub(q, s1), s2); out[3] = Add(Sub(q, s1), s2);
    };
    Vec3 p0[4], p1[4];
    ring(a, p0); ring(b, p1);
    for (int i = 0; i < 4; ++i) Quad3(p0[i], p0[(i + 1) % 4], p1[(i + 1) % 4], p1[i], col);
    Quad3(p1[0], p1[1], p1[2], p1[3], col);
}

void Blade(Vec3 hand, Color steel, Color gold)
{
    // Jian: angled blade, cross-guard, wrapped grip, pommel and a sharp tip.
    Vec3 a{hand.x + 0.10f, hand.y - 0.05f, hand.z + 0.05f};
    Vec3 tip{hand.x + 1.30f, hand.y + 0.35f, hand.z + 1.65f};
    Rod(a, tip, 0.11f, steel);
    Cone({tip.x, tip.y, tip.z}, 0.075f, 0.32f, 5, steel);
    Rod({a.x - 0.32f, a.y - 0.02f, a.z + 0.10f},
        {a.x + 0.34f, a.y + 0.02f, a.z + 0.10f}, 0.13f, gold);
    Rod({a.x, a.y, a.z - 0.34f}, {a.x, a.y, a.z + 0.02f}, 0.13f, Color{0.22f, 0.14f, 0.11f, 1});
    Sphere({a.x, a.y, a.z - 0.36f}, 0.10f, 3, 6, gold);
}

// Yishui Han-inspired wanderer (New Journey to the West 3's human swordsman):
// flowing cyan scarf, silver-leaf light armour over a cyan short tunic,
// topknot with a silver crown, travelling boots and the Ice Soul sword.
// Procedural approximation of the character's visual language only.
void HeroYishuihan(Vec3 p)
{
    g_spec = 0.14f; g_grain = 0.85f;
    const Color cyan{0.15f, 0.43f, 0.49f, 1};
    const Color scarf{0.17f, 0.66f, 0.70f, 1};
    const Color silver{0.75f, 0.81f, 0.86f, 1};
    const Color steelIce{0.46f, 0.74f, 0.92f, 1};
    const Color dark{0.12f, 0.16f, 0.20f, 1};
    const Color skin{0.86f, 0.72f, 0.57f, 1};

    // Qianli boots: dark shafts with silver cuffs.
    Cylinder({p.x - 0.20f, p.y, p.z}, 0.18f, 0.62f, 8, dark);
    Cylinder({p.x + 0.20f, p.y, p.z}, 0.18f, 0.62f, 8, dark);
    Cylinder({p.x - 0.20f, p.y, p.z + 0.55f}, 0.20f, 0.10f, 8, silver);
    Cylinder({p.x + 0.20f, p.y, p.z + 0.55f}, 0.20f, 0.10f, 8, silver);
    // Legs / short tunic hem: deliberately shorter than a long robe.
    Taper({p.x, p.y, p.z + 0.58f}, 0.46f, 0.36f, 0.55f, 9, dark);
    Taper({p.x, p.y, p.z + 1.02f}, 0.56f, 0.34f, 1.02f, 10, cyan);
    Cylinder({p.x, p.y, p.z + 1.48f}, 0.37f, 0.13f, 10, silver);
    // Silver-leaf light armour: breast plate + two leaf-like pauldrons.
    g_spec = 0.92f; g_grain = 0.30f;
    Taper({p.x, p.y, p.z + 1.58f}, 0.36f, 0.43f, 0.46f, 9, silver);
    for (int side = -1; side <= 1; side += 2)
    {
        Vec3 shoulder{p.x + 0.40f * side, p.y, p.z + 1.92f};
        Cone(shoulder, 0.27f, 0.24f, 7, silver);
        Tri({p.x + 0.18f * side, p.y - 0.10f, p.z + 1.72f},
            {p.x + 0.56f * side, p.y - 0.10f, p.z + 1.72f},
            {p.x + 0.42f * side, p.y + 0.12f, p.z + 1.42f}, silver);
    }
    g_spec = 0.14f; g_grain = 0.85f;
    // Arms in cyan sleeves.
    Cylinder({p.x - 0.45f, p.y, p.z + 1.28f}, 0.13f, 0.66f, 7, cyan);
    Cylinder({p.x + 0.45f, p.y, p.z + 1.28f}, 0.13f, 0.66f, 7, cyan);
    // Head, black topknot and silver crown (no straw hat).
    Sphere({p.x, p.y - 0.02f, p.z + 2.26f}, 0.25f, 4, 8, skin);
    Sphere({p.x, p.y + 0.04f, p.z + 2.44f}, 0.27f, 3, 8, dark);
    Cylinder({p.x, p.y, p.z + 2.62f}, 0.16f, 0.14f, 8, silver);
    Cone({p.x, p.y + 0.03f, p.z + 2.74f}, 0.13f, 0.20f, 6, silver);
    // The signature wind-blown cyan scarf: collar plus three trailing ribbons.
    Cylinder({p.x, p.y, p.z + 2.04f}, 0.30f, 0.14f, 9, scarf);
    for (int i = 0; i < 3; ++i)
    {
        float off = (i - 1) * 0.16f;
        Vec3 a{p.x - 0.26f + off, p.y + 0.20f, p.z + 2.10f};
        Vec3 b{p.x + 0.26f + off, p.y + 0.20f, p.z + 2.10f};
        // Trails toward the camera (-Y) so the scarf is visible from behind.
        float wave = 0.20f * std::sin(g_time * 2.1f + i * 1.3f);
        Vec3 c{p.x + 0.14f + off * 3.0f + wave, p.y - (1.35f + i * 0.28f),
               p.z + 2.48f - i * 0.20f + 0.12f * std::cos(g_time * 1.7f + i)};
        Tri(a, b, c, scarf);
        Tri(a, c, {a.x - 0.10f, a.y - 0.32f, a.z - 0.10f}, Shade(scarf, 0.76f));
        Tri(b, c, {b.x + 0.10f, b.y - 0.32f, b.z - 0.10f}, Shade(scarf, 0.88f));
    }
    Tri({p.x - 0.20f, p.y - 0.24f, p.z + 2.06f}, {p.x + 0.20f, p.y - 0.24f, p.z + 2.06f},
        {p.x + 0.06f, p.y - 0.34f, p.z + 1.28f}, Shade(scarf, 0.92f));
    g_spec = 0.95f; g_grain = 0.10f;
    // Ice Soul sword: pale-blue blade, silver guard, an ice crystal at the hilt.
    Blade({p.x + 0.48f, p.y, p.z + 1.55f}, steelIce, silver);
    Sphere({p.x + 0.60f, p.y, p.z + 1.66f}, 0.11f, 3, 6, steelIce);
}

// A wuxia wanderer: straw hat, robe, sash, jian and a wind-blown cape.
void Hero(Vec3 p, Color robe, Color trim, Color cape, bool hat, bool sword)
{
    const Color skin{0.86f, 0.72f, 0.56f, 1};
    const Color dark{0.13f, 0.15f, 0.18f, 1};
    Cylinder({p.x - 0.20f, p.y, p.z}, 0.17f, 0.55f, 7, dark);
    Cylinder({p.x + 0.20f, p.y, p.z}, 0.17f, 0.55f, 7, dark);
    Taper({p.x, p.y, p.z + 0.45f}, 0.66f, 0.34f, 1.55f, 10, robe);
    Cylinder({p.x, p.y, p.z + 1.52f}, 0.37f, 0.14f, 10, trim);
    Taper({p.x, p.y, p.z + 1.62f}, 0.36f, 0.42f, 0.42f, 9, robe);
    Sphere({p.x, p.y - 0.02f, p.z + 2.24f}, 0.25f, 4, 8, skin);
    Cylinder({p.x, p.y, p.z + 2.02f}, 0.27f, 0.12f, 8, trim);
    // arms
    Cylinder({p.x - 0.42f, p.y, p.z + 1.30f}, 0.13f, 0.62f, 7, robe);
    Cylinder({p.x + 0.42f, p.y, p.z + 1.30f}, 0.13f, 0.62f, 7, robe);
    if (hat)
    {
        Cone({p.x, p.y, p.z + 2.42f}, 0.70f, 0.34f, 12, Color{0.62f, 0.52f, 0.30f, 1});
        Cylinder({p.x, p.y, p.z + 2.74f}, 0.10f, 0.10f, 6, trim);
    }
    else
    {
        Sphere({p.x, p.y, p.z + 2.46f}, 0.27f, 3, 8, dark);
        Box({p.x, p.y - 0.22f, p.z + 2.22f}, {0.42f, 0.12f, 0.18f}, trim);  // face wrap
    }
    // wind-blown cape: three tapered triangles behind the figure
    for (int i = 0; i < 3; ++i)
    {
        float z = p.z + 1.65f - i * 0.45f;
        Tri({p.x - 0.34f, p.y + 0.10f, z}, {p.x + 0.34f, p.y + 0.10f, z},
            {p.x + 0.10f + i * 0.35f, p.y + 0.95f + i * 0.25f, z - 0.35f}, cape);
    }
    if (sword) Blade({p.x + 0.46f, p.y, p.z + 1.55f}, Color{0.82f, 0.86f, 0.90f, 1}, trim);
}

void BuildSky()
{
    g_sky.clear();
    for (int i = 0; i < 12; ++i)
    {
        float t = (float)i / 12.0f;
        Color c{0.055f + 0.065f * t, 0.075f + 0.085f * t, 0.105f + 0.095f * t, 1};
        Quad(g_sky, 0, (float)i * kHeight / 12.0f, (float)kWidth, (float)kHeight / 12.0f + 1.0f, c);
    }
}

// Minimal 5x7 bitmap font: 7 rows, low 5 bits = pixels left-to-right.
struct Glyph { char ch; uint8_t rows[7]; };
const Glyph kFont[] = {
    {'A',{0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}}, {'B',{0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
    {'C',{0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}}, {'D',{0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}},
    {'E',{0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}}, {'F',{0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
    {'G',{0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}}, {'H',{0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'I',{0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}}, {'J',{0x07,0x02,0x02,0x02,0x12,0x12,0x0C}},
    {'K',{0x11,0x12,0x14,0x18,0x14,0x12,0x11}}, {'L',{0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
    {'M',{0x11,0x1B,0x15,0x15,0x11,0x11,0x11}}, {'N',{0x11,0x19,0x15,0x13,0x11,0x11,0x11}},
    {'O',{0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}}, {'P',{0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
    {'Q',{0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}}, {'R',{0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
    {'S',{0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}}, {'T',{0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
    {'U',{0x11,0x11,0x11,0x11,0x11,0x11,0x0E}}, {'V',{0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
    {'W',{0x11,0x11,0x11,0x15,0x15,0x1B,0x11}}, {'X',{0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
    {'Y',{0x11,0x11,0x0A,0x04,0x04,0x04,0x04}}, {'Z',{0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
    {'0',{0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}}, {'1',{0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
    {'2',{0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}}, {'3',{0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}},
    {'4',{0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}}, {'5',{0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
    {'6',{0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}}, {'7',{0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
    {'8',{0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}}, {'9',{0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}},
    {' ',{0,0,0,0,0,0,0}}, {':',{0,0x04,0x04,0,0x04,0x04,0}}, {'/',{0x01,0x01,0x02,0x04,0x08,0x10,0x10}},
    {'-',{0,0,0,0x1F,0,0,0}}, {'|',{0x04,0x04,0x04,0x04,0x04,0x04,0x04}},
    {'.',{0,0,0,0,0,0x0C,0x0C}}, {'+',{0,0x04,0x04,0x1F,0x04,0x04,0}},
    {'(',{0x02,0x04,0x08,0x08,0x08,0x04,0x02}}, {')',{0x08,0x04,0x02,0x02,0x02,0x04,0x08}},
    {'>',{0x08,0x04,0x02,0x01,0x02,0x04,0x08}}, {'!',{0x04,0x04,0x04,0x04,0x04,0,0x04}},
};

void Text(float x, float y, const std::string& s, Color c, float scale = 2.0f)
{
    float cursor = x;
    for (char raw : s)
    {
        char ch = (raw >= 'a' && raw <= 'z') ? char(raw - 32) : raw;
        const Glyph* g = nullptr;
        for (const auto& f : kFont) if (f.ch == ch) { g = &f; break; }
        if (!g) g = &kFont[36];  // space
        for (int row = 0; row < 7; ++row)
            for (int col = 0; col < 5; ++col)
                if (g->rows[row] & (1 << (4 - col)))
                    Quad(g_hud, cursor + col * scale, y + row * scale, scale, scale, c);
        cursor += 6 * scale;
    }
}

// ---- Game state ----------------------------------------------------------
enum Stance { HARD = 0, SOFT = 1, ODD = 2 };
const char* StanceName(Stance s) { return s == HARD ? "HARD" : s == SOFT ? "SOFT" : "ODD"; }
Color StanceColor(Stance s)
{
    return s == HARD ? Color{0.86f, 0.29f, 0.23f, 1} : s == SOFT ? Color{0.25f, 0.72f, 0.66f, 1}
                                                                  : Color{0.61f, 0.43f, 0.79f, 1};
}
float Counter(Stance attack, Stance guard)
{
    if ((attack == HARD && guard == SOFT) || (attack == SOFT && guard == ODD) || (attack == ODD && guard == HARD)) return 1.5f;
    if ((guard == HARD && attack == SOFT) || (guard == ODD && attack == HARD) || (guard == SOFT && attack == ODD)) return 0.65f;
    return 1.0f;
}

struct Warden { Vec3 pos; float hp; Stance stance; float cooldown; float shift; bool active; };


// ---- Sky dome, water and analytic shadows --------------------------------
std::vector<Vertex> g_skyVerts;
std::vector<Vertex> g_waterVerts;

Color SkyColor(Vec3 dir)
{
    float t = std::min(1.0f, std::max(0.0f, (dir.z + 0.70f) / 0.95f));
    Color horizon{0.35f, 0.44f, 0.55f, 1}, zenith{0.06f, 0.12f, 0.26f, 1};
    Color c{horizon.r + (zenith.r - horizon.r) * t,
            horizon.g + (zenith.g - horizon.g) * t,
            horizon.b + (zenith.b - horizon.b) * t, 1};
    // Procedural cloud banks drifting slowly with time.
    float n = std::sin(dir.x * 9.0f + g_time * 0.06f) * std::cos(dir.y * 7.0f - g_time * 0.04f)
              + 0.5f * std::sin((dir.x + dir.y) * 15.0f + g_time * 0.09f);
    float cloud = std::min(0.70f, std::max(0.0f, (n - 0.35f) * 0.58f)) *
                  std::max(0.0f, 1.0f - t * 1.2f);
    c.r += cloud * 0.55f; c.g += cloud * 0.56f; c.b += cloud * 0.53f;
    return c;
}
void PushSky(Vec3 v, Color c) { g_skyVerts.push_back({v.x, v.y, v.z, c.r, c.g, c.b, 1}); }
void BuildSkyDome(Vec3 cam)
{
    g_skyVerts.clear();
    const int lat = 10, lon = 30;
    const float R = 520.0f;
    auto at = [&](float t, float a, Vec3& out, Vec3& dir)
    {
        dir = Vec3{std::sin(t) * std::cos(a), std::sin(t) * std::sin(a), std::cos(t)};
        out = Add(cam, Scale(dir, R));
    };
    for (int i = 0; i < lat; ++i)
        for (int j = 0; j < lon; ++j)
        {
            float t0 = 3.14159265f * i / lat, t1 = 3.14159265f * (i + 1) / lat;
            float a0 = 6.2831853f * j / lon, a1 = 6.2831853f * (j + 1) / lon;
            Vec3 q[4], d[4];
            at(t0, a0, q[0], d[0]); at(t0, a1, q[1], d[1]);
            at(t1, a1, q[2], d[2]); at(t1, a0, q[3], d[3]);
            Color c0 = SkyColor(d[0]), c1 = SkyColor(d[1]), c2 = SkyColor(d[2]), c3 = SkyColor(d[3]);
            PushSky(q[0], c0); PushSky(q[2], c2); PushSky(q[1], c1);
            PushSky(q[0], c0); PushSky(q[3], c3); PushSky(q[2], c2);
        }
    // Sun disc plus two soft halo rings along the light direction.
    Vec3 sunDir = Norm(Vec3{0.18f, 0.86f, -0.30f});   // low sun inside the camera frustum
    Vec3 sun = Add(cam, Scale(sunDir, 460.0f));
    Vec3 u = Norm(Cross(sunDir, Vec3{0, 0, 1})), v = Cross(u, sunDir);
    for (int ring = 0; ring < 2; ++ring)
    {
        float r = 15.0f + ring * 8.0f;
        Color c = ring == 0 ? Color{1.0f, 0.94f, 0.78f, 1}
                            : Color{0.95f, 0.82f, 0.58f, 1};
        for (int k = 0; k < 20; ++k)
        {
            float a0 = 6.2831853f * k / 20.0f, a1 = 6.2831853f * (k + 1) / 20.0f;
            PushSky(sun, c);
            PushSky(Add(Add(sun, Scale(u, r * std::cos(a1))), Scale(v, r * std::sin(a1))), Shade(c, 0.86f));
            PushSky(Add(Add(sun, Scale(u, r * std::cos(a0))), Scale(v, r * std::sin(a0))), Shade(c, 0.86f));
        }
    }
}

Color WaterColor(float x, float y)
{
    float wave = 0.5f + 0.5f * std::sin(x * 0.35f + g_time * 1.4f) * std::cos(y * 0.28f - g_time * 1.1f);
    float ripple = 0.5f + 0.5f * std::sin((x + y) * 1.3f - g_time * 3.0f);
    float glint = std::pow(ripple, 10.0f) * 0.30f;
    return {0.04f + 0.05f * wave + glint, 0.17f + 0.10f * wave + glint,
            0.25f + 0.12f * wave + glint, 1};
}
void PushWater(Vec3 a, Vec3 b, Vec3 c)
{
    Color ca = WaterColor(a.x, a.y), cb = WaterColor(b.x, b.y), cc = WaterColor(c.x, c.y);
    g_waterVerts.push_back({a.x, a.y, a.z, ca.r, ca.g, ca.b, 1});
    g_waterVerts.push_back({b.x, b.y, b.z, cb.r, cb.g, cb.b, 1});
    g_waterVerts.push_back({c.x, c.y, c.z, cc.r, cc.g, cc.b, 1});
}
void WaterQuad(Vec3 a, Vec3 b, Vec3 c, Vec3 d)
{
    PushWater(a, b, c); PushWater(a, c, d);
}
void BuildRiver()
{
    g_waterVerts.clear();
    const float WZ = -2.10f;
    auto centre = [](float x) { return -96.0f + 16.0f * std::sin(x * 0.020f); };
    auto half = [](float x) { return 9.0f + 3.0f * std::sin(x * 0.050f); };
    for (float x = -160.0f; x < 160.0f; x += 6.0f)
    {
        float x2 = x + 6.0f;
        for (int j = 0; j < 4; ++j)
        {
            float t0 = -1.0f + 0.5f * j, t1 = t0 + 0.5f;
            Vec3 a{x, centre(x) + half(x) * t0, WZ + 0.10f * std::sin(x * 0.4f + j + g_time * 1.7f)};
            Vec3 b{x2, centre(x2) + half(x2) * t0, WZ + 0.10f * std::sin(x2 * 0.4f + j + g_time * 1.7f)};
            Vec3 c{x2, centre(x2) + half(x2) * t1, WZ + 0.10f * std::sin(x2 * 0.4f + j + 1 + g_time * 1.7f)};
            Vec3 d{x, centre(x) + half(x) * t1, WZ + 0.10f * std::sin(x * 0.4f + j + 1 + g_time * 1.7f)};
            WaterQuad(a, b, c, d);
        }
        // Foam along both banks.
        for (int side = -1; side <= 1; side += 2)
        {
            Vec3 f0{x, centre(x) + half(x) * side, WZ + 0.16f};
            Vec3 f1{x2, centre(x2) + half(x2) * side, WZ + 0.16f};
            Vec3 f2{x2, centre(x2) + half(x2) * side * 0.92f, WZ + 0.16f};
            Vec3 f3{x, centre(x) + half(x) * side * 0.92f, WZ + 0.16f};
            Color foam{0.62f, 0.72f, 0.74f, 1};
            auto pf = [&](Vec3 q) { g_waterVerts.push_back({q.x, q.y, q.z, foam.r, foam.g, foam.b, 1}); };
            pf(f0); pf(f1); pf(f2); pf(f0); pf(f2); pf(f3);
        }
    }
}
void BuildLake(float cx, float cy, float rx, float ry)
{
    const float WZ = -2.05f;
    const int rings = 6, sectors = 28;
    auto pt = [&](int ri, int si, Vec3& out)
    {
        float r = (float)ri / rings, a = 6.2831853f * si / sectors;
        float wave = 0.09f * std::sin(r * 9.0f + a * 3.0f - g_time * 1.8f);
        out = {cx + rx * r * std::cos(a), cy + ry * r * std::sin(a), WZ + wave};
    };
    for (int i = 0; i < rings; ++i)
        for (int j = 0; j < sectors; ++j)
        {
            Vec3 a, b, c, d;
            pt(i, j, a); pt(i + 1, j, b); pt(i + 1, j + 1, c); pt(i, j + 1, d);
            WaterQuad(a, b, c, d);
        }
    // Shallow pale shoreline ring.
    for (int j = 0; j < sectors; ++j)
    {
        Vec3 a, b, c, d;
        pt(rings, j, a); pt(rings, j + 1, b);
        float a0 = 6.2831853f * j / sectors, a1 = 6.2831853f * (j + 1) / sectors;
        c = {cx + rx * 1.02f * std::cos(a1), cy + ry * 1.02f * std::sin(a1), WZ - 0.12f};
        d = {cx + rx * 1.02f * std::cos(a0), cy + ry * 1.02f * std::sin(a0), WZ - 0.12f};
        Color shore{0.16f, 0.26f, 0.28f, 1};
        auto ps = [&](Vec3 q) { g_waterVerts.push_back({q.x, q.y, q.z, shore.r, shore.g, shore.b, 1}); };
        ps(a); ps(b); ps(c); ps(a); ps(c); ps(d);
    }
}
void RiverAndBridge();
void BuildWater()
{
    BuildRiver();
    BuildLake(62.0f, -66.0f, 30.0f, 22.0f);
    BuildLake(-112.0f, 58.0f, 26.0f, 19.0f);
    BuildLake(12.0f, 28.0f, 14.0f, 10.0f);
    // Bridge is recorded last in the water batch so it composites above water.
    g_target = &g_waterVerts;
    RiverAndBridge();
    g_target = &g_verts;
}

// ---- Open-world terrain & landmarks ---------------------------------------
float TerrainH(float x, float y)
{
    float r = std::sqrt(x * x + y * y);
    float flat = std::min(1.0f, std::max(0.0f, (r - 22.0f) / 28.0f));
    float h = (1.7f * std::sin(x * 0.035f) * std::cos(y * 0.031f)
               + 3.1f * std::sin((x + y) * 0.014f)
               + 1.2f * std::cos(x * 0.09f + y * 0.07f)) * flat;
    h += std::max(0.0f, y - 58.0f) * 0.27f;                    // northern snow ridge
    h += std::max(0.0f, -x - 72.0f) * 0.10f;                   // western hills
    h -= 3.0f * std::exp(-((y + 95.0f) * (y + 95.0f)) / 900.0f);  // river valley
    float d1 = ((x - 62.0f) / 34.0f) * ((x - 62.0f) / 34.0f) + ((y + 66.0f) / 26.0f) * ((y + 66.0f) / 26.0f);
    float d2 = ((x + 112.0f) / 30.0f) * ((x + 112.0f) / 30.0f) + ((y - 58.0f) / 23.0f) * ((y - 58.0f) / 23.0f);
    float d3 = ((x - 12.0f) / 17.0f) * ((x - 12.0f) / 17.0f)
               + ((y - 28.0f) / 13.0f) * ((y - 28.0f) / 13.0f);
    h -= 7.0f * std::exp(-d1 * 2.0f) + 7.0f * std::exp(-d2 * 2.0f)
         + 5.0f * std::exp(-d3 * 2.0f);  // lake basins
    float cy = -96.0f + 16.0f * std::sin(x * 0.020f);
    h -= 4.0f * std::exp(-((y - cy) * (y - cy)) / 160.0f);             // river bed
    return h;
}
bool WaterMask(float x, float y)
{
    float cy = -96.0f + 16.0f * std::sin(x * 0.020f);
    if (std::fabs(y - cy) < 13.5f) return true;
    float d1 = ((x - 62.0f) / 34.0f) * ((x - 62.0f) / 34.0f)
               + ((y + 66.0f) / 26.0f) * ((y + 66.0f) / 26.0f);
    float d2 = ((x + 112.0f) / 30.0f) * ((x + 112.0f) / 30.0f)
               + ((y - 58.0f) / 23.0f) * ((y - 58.0f) / 23.0f);
    float d3 = ((x - 12.0f) / 17.0f) * ((x - 12.0f) / 17.0f)
               + ((y - 28.0f) / 13.0f) * ((y - 28.0f) / 13.0f);
    return d1 < 1.15f || d2 < 1.15f || d3 < 1.15f;
}
Color TerrainColor(float h, float x, float y)
{
    if (WaterMask(x, y)) return {0.14f, 0.30f, 0.40f, 1};                  // river / lakes
    if (h > 9.0f) return {0.76f, 0.80f, 0.83f, 1};                        // snow
    if (h > 3.0f) return {0.46f, 0.45f, 0.38f, 1};                        // rock
    float n = 0.5f + 0.5f * std::sin(x * 0.12f + y * 0.09f);
    return {0.26f + 0.08f * n, 0.40f + 0.09f * n, 0.25f + 0.05f * n, 1}; // grass
}
void BuildTerrain()
{
    const int N = 64;
    const float S = 320.0f, cell = S / N;
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N; ++j)
        {
            float x0 = -S * 0.5f + i * cell, y0 = -S * 0.5f + j * cell;
            float x1 = x0 + cell, y1 = y0 + cell;

            Vec3 a{x0, y0, TerrainH(x0, y0)}, b{x1, y0, TerrainH(x1, y0)};
            Vec3 c{x1, y1, TerrainH(x1, y1)}, d{x0, y1, TerrainH(x0, y1)};
            float hm = (a.z + b.z + c.z + d.z) * 0.25f;
            Color col = TerrainColor(hm, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f);
            Vec3 n = Norm(Cross(Sub(b, a), Sub(d, a)));
            Push(a, LightAt(a, n, col)); Push(b, LightAt(b, n, col)); Push(c, LightAt(c, n, col));
            Push(a, LightAt(a, n, col)); Push(c, LightAt(c, n, col)); Push(d, LightAt(d, n, col));
        }
}
void StoneRoad(Vec3 from, Vec3 to, float width = 3.4f)
{
    float dx = to.x - from.x, dy = to.y - from.y;
    float len = std::sqrt(dx * dx + dy * dy);
    int n = (int)(len / 4.6f);
    const Color stone{0.44f, 0.46f, 0.44f, 1};
    for (int i = 0; i <= n; ++i)
    {
        float t = (float)i / std::max(1, n);
        float x = from.x + dx * t, y = from.y + dy * t;
        Box({x, y, TerrainH(x, y) + 0.06f}, {width, 4.1f, 0.10f}, stone);
    }
}
void Pagoda(float x, float y)
{
    const Color wood{0.36f, 0.22f, 0.15f, 1}, tile{0.18f, 0.28f, 0.32f, 1}, gold{0.86f, 0.70f, 0.32f, 1};
    float z = TerrainH(x, y);
    Box({x, y, z + 0.4f}, {11, 11, 0.8f}, {0.44f, 0.44f, 0.41f, 1});
    for (int k = 0; k < 5; ++k)
    {
        float w = 8.0f - k * 1.1f;
        float zb = z + 0.8f + k * 3.0f;
        for (int sx = -1; sx <= 1; sx += 2)
            for (int sy = -1; sy <= 1; sy += 2)
                Cylinder({x + sx * w * 0.36f, y + sy * w * 0.36f, zb}, 0.26f, 2.2f, 8, wood);
        Roof({x, y, zb + 2.2f}, w + 1.6f, w + 1.6f, 1.15f, tile, gold);
    }
    Cone({x, y, z + 16.0f}, 0.35f, 2.4f, 8, gold);
}
void SmallHouse(float x, float y, float w, Color wall, Color tile)
{
    float z = TerrainH(x, y);
    Box({x, y, z + 1.3f}, {w, w * 0.78f, 2.6f}, wall);
    Roof({x, y, z + 2.6f}, w + 2.2f, w * 0.78f + 2.0f, 1.5f, tile, {0.78f, 0.64f, 0.34f, 1});
    Box({x, y - w * 0.40f, z + 0.9f}, {1.0f, 0.16f, 1.8f}, {0.28f, 0.18f, 0.12f, 1});
}
void BambooCluster(float x, float y, int count)
{
    const Color bamboo{0.30f, 0.55f, 0.30f, 1}, leaf{0.20f, 0.43f, 0.24f, 1};
    for (int i = 0; i < count; ++i)
    {
        float a = 6.2831853f * i / count;
        float rr = 2.0f + (i % 4) * 2.4f;
        float bx = x + rr * std::cos(a), by = y + rr * std::sin(a);
        float z = TerrainH(bx, by);
        Cylinder({bx, by, z}, 0.13f, 4.8f + (i % 3) * 0.7f, 7, bamboo);
        Cone({bx, by, z + 4.2f}, 1.0f, 1.6f, 6, leaf);
    }
}
void RiverAndBridge()
{
    // Wooden bridge across the ford.
    for (int i = -5; i <= 5; ++i)
        Box({0, -96.0f + i * 1.8f, -1.9f}, {4.2f, 1.7f, 0.18f}, {0.40f, 0.28f, 0.18f, 1});
    for (int side = -1; side <= 1; side += 2)
        for (int i = -5; i <= 5; i += 2)
            Cylinder({side * 2.0f, -96.0f + i * 1.8f, -1.8f}, 0.10f, 1.1f, 6,
                     {0.34f, 0.24f, 0.16f, 1});
}
void FarMountains()
{
    const Color farCol{0.20f, 0.28f, 0.34f, 1}, snowCol{0.62f, 0.68f, 0.72f, 1};
    for (int i = 0; i < 22; ++i)
    {
        float a = 6.2831853f * i / 22.0f;
        float x = 232.0f * std::cos(a), y = 232.0f * std::sin(a);
        Cone({x, y, -5.0f}, 20.0f, 22.0f + (i % 4) * 6.0f, 7, i % 3 == 0 ? snowCol : farCol);
    }
}

struct Game
{
    Vec3 player{3, 3, 0};
    float hp = 140, maxHp = 140, qi = 60, maxQi = 60;
    Stance stance = HARD;
    int breach = 0, chapter = 1, kills = 0, frames = 0;
    float strikeCd = 0;
    bool over = false;
    std::vector<Warden> wardens;
    char title[256]{};
    float NearestFoe() const
    {
        float best = 1e9f;
        for (const auto& w : wardens)
        {
            if (!w.active) continue;
            float dx = player.x - w.pos.x, dy = player.y - w.pos.y;
            best = std::min(best, std::sqrt(dx * dx + dy * dy));
        }
        return best;
    }
    const char* Region() const
    {
        if (player.y > 58) return "SNOW RIDGE";
        if (player.x > 58) return "BAMBOO SEA";
        if (player.x < -58 && player.y > -55) return "ANCIENT PAGODA";
        if (player.y < -58) return "RIVER FORD";
        if (player.x < -58) return "WESTERN HILLS";
        return "MOUNTAIN GATE";
    }

    Game()
    {
        const Vec3 spots[6] = {{-12,-8,0},{12,-8,0},{-95,-25,0},{85,10,0},{0,90,0},{0,-95,0}};
        for (int i = 0; i < 6; ++i)
            wardens.push_back({spots[i], 60.0f, Stance(i % 3), 0.0f, 4.0f + i, i < 3});
    }

    void Update(float dt)
    {
        ++frames;
        player.z = TerrainH(player.x, player.y);
        if (over) return;
        strikeCd = std::max(0.0f, strikeCd - dt);
        qi = std::min(maxQi, qi + 4.0f * dt);

        float dx = 0, dy = 0;
        if (GetAsyncKeyState('W') & 0x8000) dy += 1;
        if (GetAsyncKeyState('S') & 0x8000) dy -= 1;
        if (GetAsyncKeyState('D') & 0x8000) dx += 1;
        if (GetAsyncKeyState('A') & 0x8000) dx -= 1;
        if (dx != 0 || dy != 0)
        {
            bool sprint = (GetAsyncKeyState(VK_SHIFT) & 0x8000) && qi > 4;
            float speed = sprint ? 11.0f : 5.5f;
            if (sprint) qi = std::max(0.0f, qi - 12.0f * dt);
            float len = std::sqrt(dx * dx + dy * dy);
            player.x += dx / len * speed * dt;
            player.y += dy / len * speed * dt;
        }
        if (GetAsyncKeyState('1') & 0x8000) stance = HARD;
        if (GetAsyncKeyState('2') & 0x8000) stance = SOFT;
        if (GetAsyncKeyState('3') & 0x8000) stance = ODD;
        if ((GetAsyncKeyState('Q') & 0x8000) && qi < maxQi - 1) qi = std::min(maxQi, qi + 18);
        if ((GetAsyncKeyState(VK_SPACE) & 0x8000) && strikeCd <= 0 && qi >= 6)
        {
            qi -= 6; strikeCd = 0.4f;
            for (auto& w : wardens)
            {
                if (!w.active) continue;
                float d = std::sqrt((player.x - w.pos.x) * (player.x - w.pos.x) + (player.y - w.pos.y) * (player.y - w.pos.y));
                if (d > 4.5f) continue;
                bool crit = breach >= 4;
                float dmg = std::round(20.0f * Counter(stance, w.stance) * (crit ? 2.0f : 1.0f));
                w.hp -= dmg;
                breach = crit ? 0 : std::min(4, breach + 1);
                if (w.hp <= 0)
                {
                    w.active = false; ++kills;
                    if (chapter == 1 && kills >= 3)
                    {
                        chapter = 2;
                        for (int i = 3; i < (int)wardens.size(); ++i) wardens[i].active = true;
                    }
                    else if (chapter == 2 && kills == (int)wardens.size()) { chapter = 3; over = true; }
                }
            }
        }
        for (auto& w : wardens)
        {
            if (!w.active) continue;
            w.cooldown = std::max(0.0f, w.cooldown - dt);
            w.shift -= dt;
            if (w.shift <= 0) { w.shift = 4; w.stance = Stance((w.stance + 1) % 3); }
            float dx2 = player.x - w.pos.x, dy2 = player.y - w.pos.y;
            float d = std::sqrt(dx2 * dx2 + dy2 * dy2);
            if (d < 2.0f && w.cooldown <= 0)
            {
                w.cooldown = 2.0f;
                hp -= std::round(8.0f * Counter(w.stance, stance));
                if (hp <= 0) { hp = 0; over = true; }
            }
            else if (d < 24.0f && d > 0.001f)
            {
                float step = 1.3f * dt / d;
                w.pos.x += dx2 * step; w.pos.y += dy2 * step;
            }
        }
        std::snprintf(title, sizeof(title),
                      "WanderingBlade | %s | HP %d  QI %d  %s  CH %d  WARDENS %d/6",
                      Region(), (int)hp, (int)qi, StanceName(stance), chapter, kills);
    }

    void BuildWorld()
    {
        g_verts.clear();
        g_spec = 0.06f; g_grain = 0.55f;
        g_occluders.clear();
        g_occluders.push_back({{0, -16.6f, 3.0f}, 5.0f});
        g_occluders.push_back({{0, 12.5f, 4.0f}, 5.0f});
        g_occluders.push_back({{-95, -25, 9.0f}, 7.0f});
        g_occluders.push_back({{85, 10, 3.0f}, 4.5f});
        g_occluders.push_back({{0, 90, 4.0f}, 5.0f});
        g_occluders.push_back({{0, -95, 2.0f}, 3.5f});
        g_occluders.push_back({{player.x, player.y, player.z + 2.0f}, 2.0f});
        for (const auto& w : wardens)
            if (w.active) g_occluders.push_back({{w.pos.x, w.pos.y, TerrainH(w.pos.x, w.pos.y) + 2.0f}, 1.8f});
        BuildWater();
        BuildTerrain();
        FarMountains();
        StoneRoad({0, -16}, {0, 90});
        StoneRoad({0, 0}, {85, 10});
        StoneRoad({0, 0}, {-95, -25});
        StoneRoad({0, -16}, {0, -95});
        const Color ground{0.27f, 0.30f, 0.27f, 1};
        const Color stone{0.40f, 0.43f, 0.42f, 1};
        const Color wall{0.64f, 0.60f, 0.51f, 1};
        const Color tile{0.19f, 0.29f, 0.33f, 1};
        const Color vermilion{0.68f, 0.17f, 0.13f, 1};
        const Color gold{0.87f, 0.71f, 0.33f, 1};
        const Color bamboo{0.30f, 0.55f, 0.30f, 1};
        const Color leaf{0.20f, 0.43f, 0.24f, 1};
        const Color wood{0.36f, 0.24f, 0.16f, 1};

        // Courtyard ground and a central flagstone path.
        Box({0, 0, -0.30f}, {30, 30, 0.60f}, ground);
        for (int i = -6; i <= 6; ++i)
            Box({0, (float)i * 2.0f, 0.02f}, {3.4f, 1.82f, 0.07f}, stone);
        for (int i = -8; i <= 8; ++i)
            Box({(float)i * 2.2f, 0, -0.01f}, {0.07f, 28, 0.03f}, Shade(stone, 0.72f));

        // Perimeter walls with dark tiled coping.
        for (int i = -9; i <= 9; i += 6)
        {
            for (int side = -1; side <= 1; side += 2)
            {
                Box({(float)i, 14.0f * side, 1.05f}, {5.8f, 0.85f, 2.1f}, wall);
                Roof({(float)i, 14.0f * side, 2.10f}, 6.4f, 1.5f, 0.55f, tile, gold);
                Box({14.0f * side, (float)i, 1.05f}, {0.85f, 5.8f, 2.1f}, wall);
            }
        }

        // Mountain gate (paifang) on the south side: red pillars, beams, tiled eaves, plaque.
        for (int side = -1; side <= 1; side += 2)
            Cylinder({(float)(3.2 * side), -16.6f, 0}, 0.36f, 4.6f, 10, vermilion);
        Box({0, -16.6f, 3.7f}, {7.4f, 0.55f, 0.55f}, vermilion);
        Box({0, -16.6f, 4.25f}, {7.0f, 0.35f, 0.30f}, wood);
        Roof({0, -16.6f, 4.55f}, 9.2f, 1.9f, 1.05f, tile, gold);
        Box({0, -17.05f, 3.15f}, {2.6f, 0.16f, 0.85f}, gold);

        // North pavilion: four pillars, a wide tiled roof, stone steps.
        for (int sx = -1; sx <= 1; sx += 2)
            for (int sy = -1; sy <= 1; sy += 2)
                Cylinder({(float)(3.0 * sx), 12.5f + 2.0f * sy, 0}, 0.30f, 3.6f, 9, vermilion);
        Box({0, 12.5f, 3.65f}, {7.0f, 5.0f, 0.30f}, wood);
        Roof({0, 12.5f, 3.85f}, 8.4f, 6.2f, 1.65f, tile, gold);
        for (int i = 0; i < 3; ++i)
            Box({0, 9.0f - i * 0.6f, 0.16f - i * 0.05f}, {5.0f, 0.62f, 0.18f}, stone);

        // Four stone lanterns with warm glowing light boxes.
        for (int sx = -1; sx <= 1; sx += 2)
            for (int sy = -1; sy <= 1; sy += 2)
            {
                float x = 7.0f * sx, y = 7.0f * sy;
                Box({x, y, 0.22f}, {0.9f, 0.9f, 0.44f}, stone);
                Cylinder({x, y, 0.66f}, 0.18f, 1.35f, 8, stone);
                Box({x, y, 2.10f}, {0.78f, 0.78f, 0.62f}, Color{0.95f, 0.72f, 0.36f, 1});
                Cone({x, y, 2.72f}, 0.72f, 0.55f, 4, tile);
            }

        // Bamboo grove around the outside.
        for (int i = 0; i < 14; ++i)
        {
            float a = 6.2831853f * i / 14.0f;
            float x = 21.0f * std::cos(a), y = 21.0f * std::sin(a);
            Cylinder({x, y, 0}, 0.11f, 4.6f, 7, bamboo);
            for (int k = 1; k < 4; ++k)
                Box({x, y, (float)k * 1.15f}, {0.28f, 0.28f, 0.07f}, Shade(leaf, 0.75f));
            Cone({x, y, 4.2f}, 0.95f, 1.5f, 6, leaf);
        }

        // Regional landmarks across the open world.
        Pagoda(-95, -25);
        BambooCluster(85, 10, 16);
        SmallHouse(85, 10, 7.0f, {0.60f, 0.57f, 0.49f, 1}, {0.18f, 0.28f, 0.32f, 1});
        for (int k = -1; k <= 1; ++k)
            SmallHouse(k * 12.0f, 90 + (k % 2) * 8.0f, 7.5f,
                       {0.62f, 0.59f, 0.51f, 1}, {0.20f, 0.29f, 0.33f, 1});
        for (int k = 0; k < 4; ++k)
            Cone({-22.0f + k * 14.0f, 108.0f, TerrainH(-22.0f + k * 14.0f, 108.0f)},
                 3.2f, 9.0f, 7, {0.24f, 0.36f, 0.30f, 1});
        SmallHouse(0, -95, 6.0f, {0.55f, 0.50f, 0.42f, 1}, {0.18f, 0.26f, 0.30f, 1});
        Box({12, -96, -2.2f}, {9, 3.4f, 1.3f}, {0.34f, 0.24f, 0.16f, 1});
        Cone({12, -96, -0.9f}, 2.6f, 5.0f, 5, {0.70f, 0.68f, 0.60f, 1});
        for (int k = 0; k < 12; ++k)
        {
            float a = 6.2831853f * k / 12.0f;
            float bx = 60.0f + 32.0f * std::cos(a), by = 60.0f + 32.0f * std::sin(a);
            Cylinder({bx, by, TerrainH(bx, by)}, 0.14f, 5.0f, 7, {0.30f, 0.55f, 0.30f, 1});
            Cone({bx, by, TerrainH(bx, by) + 4.4f}, 1.0f, 1.7f, 6, {0.20f, 0.43f, 0.24f, 1});
        }

        // Characters: the wanderer and the active wardens, all as assembled models.
        GroundShadow({player.x, player.y, 0}, 1.05f);
        for (const auto& w : wardens)
            if (w.active) GroundShadow({w.pos.x, w.pos.y, TerrainH(w.pos.x, w.pos.y)}, 0.95f);
        g_modelScale = 1.7f;
        g_modelOrigin = {player.x, player.y, player.z};
        if (!g_artActive) HeroYishuihan(g_modelOrigin);
        for (const auto& w : wardens)
        {
            if (!w.active) continue;
            Color accent = StanceColor(w.stance);
            g_modelOrigin = {w.pos.x, w.pos.y, TerrainH(w.pos.x, w.pos.y)};
            Hero(g_modelOrigin, Shade(StanceColor(w.stance), 0.42f), accent,
                 Shade(accent, 0.75f), false, true);
        }
        g_modelScale = 1.0f;
        // Sword-qi ring marking the strike range.
        for (int i = 0; i < 16; ++i)
        {
            float a = 6.2831853f * i / 16.0f;
            Cone({player.x + std::cos(a) * 4.5f, player.y + std::sin(a) * 4.5f,
                  TerrainH(player.x, player.y) + 0.06f},
                 0.14f, 0.22f, 4, gold);
        }
    }

    void BuildHud()
    {
        g_hud.clear();
        Color panel{0.06f, 0.08f, 0.10f, 0.94f};
        Quad(g_hud, 0, 0, 470, 132, panel);
        Color gold{0.94f, 0.84f, 0.58f, 1}, white{0.90f, 0.93f, 0.96f, 1}, muted{0.62f, 0.70f, 0.72f, 1};
        Text(14, 10, "WANDERING BLADE", gold, 2.4f);
        char line[128];
        std::snprintf(line, sizeof(line), "CH %d  %s  POS %d %d", chapter, Region(),
                      (int)player.x, (int)player.y);
        Text(14, 32, line, white, 2.0f);
        std::snprintf(line, sizeof(line), "HP %d/%d  QI %d/%d  %s  BREACH %d/4  WARDENS %d/6  FOE %dm",
                      (int)hp, (int)maxHp, (int)qi, (int)maxQi, StanceName(stance), breach, kills,
                      (int)NearestFoe());
        Text(14, 54, line, white, 2.0f);
        // HP / QI bars.
        Quad(g_hud, 14, 76, 440, 12, {0.18f, 0.18f, 0.20f, 1});
        Quad(g_hud, 14, 76, 440 * std::max(0.0f, hp / maxHp), 12, {0.78f, 0.24f, 0.20f, 1});
        Quad(g_hud, 14, 92, 440, 8, {0.18f, 0.18f, 0.20f, 1});
        Quad(g_hud, 14, 92, 440 * std::max(0.0f, qi / maxQi), 8, {0.24f, 0.62f, 0.55f, 1});
        Text(14, 108, "WASD MOVE  1/2/3 STANCE  SPACE STRIKE  Q GATHER", muted, 1.6f);
        // Open-world minimap: terrain tiles, region outposts, player and foes.
        float mx = (float)kWidth - 172.0f, my = 34.0f, ms = 148.0f;
        Quad(g_hud, mx - 7, my - 7, ms + 14, ms + 14, panel);
        for (int i = 0; i < 12; ++i)
            for (int j = 0; j < 12; ++j)
            {
                float wx = -160.0f + (i + 0.5f) * 320.0f / 12.0f;
                float wy = -160.0f + (j + 0.5f) * 320.0f / 12.0f;
                Color tc = TerrainColor(TerrainH(wx, wy), wx, wy);
                Quad(g_hud, mx + i * ms / 12.0f, my + (11 - j) * ms / 12.0f,
                     ms / 12.0f + 0.6f, ms / 12.0f + 0.6f, Shade(tc, 0.85f));
            }
        auto dot = [&](float wx, float wy, Color c, float r)
        {
            float px = mx + (wx + 160.0f) / 320.0f * ms;
            float py = my + (160.0f - wy) / 320.0f * ms;
            Quad(g_hud, px - r, py - r, r * 2, r * 2, c);
        };
        dot(-95, -25, white, 2.0f); dot(85, 10, white, 2.0f);
        dot(0, 90, white, 2.0f); dot(0, -95, white, 2.0f);
        for (const auto& w : wardens) if (w.active) dot(w.pos.x, w.pos.y, {0.86f, 0.24f, 0.20f, 1}, 2.6f);
        dot(player.x, player.y, gold, 3.4f);
        Text(mx, my + ms + 10, "JIANGHU MAP", muted, 1.4f);
    }
};


// ---- Art asset pipeline --------------------------------------------------
// OBJ/MTL (tinyobjloader) + diffuse textures (stb_image) -> normalized,
// textured triangle soup -> D3D11 vertex buffer. Geometry is imported once;
// per-frame Gouraud+spec+fog shading still happens in LightAt().
struct ArtTri { Vec3 p[3], n[3]; Color c[3]; };
struct ArtTex { int w = 0, h = 0, ch = 0; unsigned char* px = nullptr; };
std::vector<ArtTri> g_artTris;
std::vector<Vertex> g_artVerts;
bool g_artReady = false;
std::string g_artInfo;
void DrawBatch(const std::vector<Vertex>& v, const Mat4& vp);

Color SampleArtTex(const ArtTex& t, float u, float v, Color fallback)
{
    if (!t.px || t.w <= 0 || t.h <= 0) return fallback;
    int x = (int)(u * t.w) % t.w; if (x < 0) x += t.w;
    int y = (int)((1.0f - v) * t.h) % t.h; if (y < 0) y += t.h;
    const unsigned char* q = t.px + (size_t)(y * t.w + x) * t.ch;
    return {q[0] / 255.0f * fallback.r, q[1] / 255.0f * fallback.g,
            q[2] / 255.0f * fallback.b, 1.0f};
}

std::string ExeDir()
{
    char path[512]{};
    GetModuleFileNameA(nullptr, path, sizeof(path) - 1);
    std::string s(path);
    size_t i = s.find_last_of("\\/");
    return i == std::string::npos ? std::string(".") : s.substr(0, i);
}

std::string FirstFileWithExt(const std::string& dir, const std::string& ext)
{
    WIN32_FIND_DATAA fd{};
    HANDLE h = FindFirstFileA((dir + "\\*" + ext).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return "";
    std::string name = fd.cFileName;
    FindClose(h);
    return name;
}

bool LoadArtAsset(const std::string& dir)
{
    std::string obj = FirstFileWithExt(dir, ".obj");
    if (obj.empty()) { g_artInfo = "no .obj in art/"; return false; }
    tinyobj::ObjReaderConfig cfg;
    cfg.mtl_search_path = dir;
    tinyobj::ObjReader reader;
    if (!reader.ParseFromFile(dir + "\\" + obj, cfg))
    {
        g_artInfo = "OBJ parse failed: " + reader.Error();
        return false;
    }
    const auto& attrib = reader.GetAttrib();
    const auto& shapes = reader.GetShapes();
    const auto& mats = reader.GetMaterials();

    std::vector<ArtTex> texs(mats.size());
    for (size_t i = 0; i < mats.size(); ++i)
    {
        if (!mats[i].diffuse_texname.empty())
            texs[i].px = stbi_load((dir + "\\" + mats[i].diffuse_texname).c_str(),
                                   &texs[i].w, &texs[i].h, &texs[i].ch, 0);
    }

    // Generated OBJs often ship UVs but no normals: accumulate adjacent face
    // normals per vertex index once, then use them as smooth vertex normals.
    std::vector<Vec3> smoothN(attrib.vertices.size() / 3, Vec3{0, 0, 0});
    for (const auto& shape : shapes)
    {
        const auto& ix = shape.mesh.indices;
        for (size_t f = 0; f + 2 < ix.size(); f += 3)
        {
            auto vtx = [&](int k)
            {
                const float* q = &attrib.vertices[3 * (size_t)ix[f + k].vertex_index];
                return Vec3{q[0], q[1], q[2]};
            };
            Vec3 fn = Cross(Sub(vtx(1), vtx(0)), Sub(vtx(2), vtx(0)));
            for (int k = 0; k < 3; ++k)
                if (ix[f + k].vertex_index >= 0)
                    smoothN[(size_t)ix[f + k].vertex_index] = Add(smoothN[(size_t)ix[f + k].vertex_index], fn);
        }
    }
    for (auto& n : smoothN) n = Norm(n);

    std::vector<ArtTri> raw;
    for (const auto& shape : shapes)
    {
        const auto& ind = shape.mesh.indices;
        const auto& matids = shape.mesh.material_ids;
        for (size_t f = 0; f + 2 < ind.size(); f += 3)
        {
            int mid = (f / 3 < matids.size()) ? matids[f / 3] : -1;
            Color kd{0.85f, 0.85f, 0.85f, 1};
            if (mid >= 0 && mid < (int)mats.size())
                kd = Color{(float)mats[mid].diffuse[0], (float)mats[mid].diffuse[1],
                           (float)mats[mid].diffuse[2], 1};
            ArtTri t{};
            for (int k = 0; k < 3; ++k)
            {
                const auto& ix = ind[f + k];
                if (ix.vertex_index >= 0)
                {
                    const float* v = &attrib.vertices[3 * (size_t)ix.vertex_index];
                    t.p[k] = {v[0], v[1], v[2]};
                }
                if (ix.normal_index >= 0 && !attrib.normals.empty())
                {
                    const float* n = &attrib.normals[3 * (size_t)ix.normal_index];
                    t.n[k] = {n[0], n[1], n[2]};
                }
                else if (ix.vertex_index >= 0 && (size_t)ix.vertex_index < smoothN.size())
                    t.n[k] = smoothN[(size_t)ix.vertex_index];
                float u = 0, vv = 0;
                if (ix.texcoord_index >= 0)
                {
                    const float* t2 = &attrib.texcoords[2 * (size_t)ix.texcoord_index];
                    u = t2[0]; vv = t2[1];
                }
                t.c[k] = SampleArtTex(mid >= 0 && mid < (int)texs.size() ? texs[mid] : ArtTex{}, u, vv, kd);
            }
            if (Dot(t.n[0], t.n[0]) < 0.01f)
            {
                Vec3 fn = Norm(Cross(Sub(t.p[1], t.p[0]), Sub(t.p[2], t.p[0])));
                t.n[0] = t.n[1] = t.n[2] = fn;
            }
            raw.push_back(t);
        }
    }
    for (auto& t : texs) stbi_image_free(t.px);
    if (raw.empty()) { g_artInfo = "no triangles"; return false; }

    Vec3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
    for (const auto& t : raw) for (int k = 0; k < 3; ++k)
    {
        lo.x = std::min(lo.x, t.p[k].x); hi.x = std::max(hi.x, t.p[k].x);
        lo.y = std::min(lo.y, t.p[k].y); hi.y = std::max(hi.y, t.p[k].y);
        lo.z = std::min(lo.z, t.p[k].z); hi.z = std::max(hi.z, t.p[k].z);
    }
    float ry = hi.y - lo.y, rz = hi.z - lo.z;
    bool yUp = ry > rz * 1.15f;
    auto conv = [&](Vec3 v) { return yUp ? Vec3{v.x, -v.z, v.y} : Vec3{v.x, v.y, v.z}; };
    Vec3 a = conv(lo), b = conv(hi);
    Vec3 l2{std::min(a.x,b.x), std::min(a.y,b.y), std::min(a.z,b.z)};
    Vec3 h2{std::max(a.x,b.x), std::max(a.y,b.y), std::max(a.z,b.z)};
    float scale = 2.8f / std::max(0.001f, h2.z - l2.z);
    Vec3 center{(l2.x + h2.x) * 0.5f, (l2.y + h2.y) * 0.5f, l2.z};
    for (auto& t : raw) for (int k = 0; k < 3; ++k)
    {
        Vec3 q = conv(t.p[k]);
        t.p[k] = Scale(Sub(q, center), scale);
        t.n[k] = Norm(conv(t.n[k]));
    }
    g_artTris = std::move(raw);
    g_artReady = true;
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s: %zu tris, %s-up, scale %.3f",
                  obj.c_str(), g_artTris.size(), yUp ? "Y" : "Z", scale);
    g_artInfo = buf;
    return true;
}

void DrawArtAsset(Vec3 pos, float scale, float yaw, const Mat4& vp)
{
    if (!g_artReady) return;
    g_artVerts.clear();
    float cy = std::cos(yaw), sy = std::sin(yaw);
    float prevSpec = g_spec;
    g_spec = 0.20f;
    for (const auto& t : g_artTris)
    {
        for (int k = 0; k < 3; ++k)
        {
            Vec3 q = Scale(t.p[k], scale);
            Vec3 w{pos.x + q.x * cy - q.y * sy, pos.y + q.x * sy + q.y * cy, pos.z + q.z};
            Vec3 n{t.n[k].x * cy - t.n[k].y * sy, t.n[k].x * sy + t.n[k].y * cy, t.n[k].z};
            Color lit = LightAt(w, n, t.c[k]);
            g_artVerts.push_back({w.x, w.y, w.z, lit.r, lit.g, lit.b, 1.0f});
        }
    }
    g_spec = prevSpec;
    DrawBatch(g_artVerts, vp);
}

const char* kShader = R"(
cbuffer C : register(b0) { float4x4 VP; };
struct Vin { float3 p : POSITION; float4 c : COLOR; };
struct Vout { float4 p : SV_POSITION; float4 c : COLOR; };
// C++ sends row-vector matrices packed row-major; HLSL's default column_major
// reading transposes them, so mul(VP, v) == v * VP_row. This keeps the
// perspective w = -z_eye correct (row_major + mul(v, VP) lost the view translation).
Vout VS(Vin i) { Vout o; o.p = mul(VP, float4(i.p, 1.0)); o.c = i.c; return o; }
float4 PS(Vout i) : SV_TARGET { return i.c; }
)";

ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
IDXGISwapChain* g_swap = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
ID3D11Buffer* g_vb = nullptr;
ID3D11Buffer* g_cb = nullptr;
ID3D11VertexShader* g_vs = nullptr;
ID3D11PixelShader* g_ps = nullptr;
ID3D11InputLayout* g_layout = nullptr;
HWND g_hwnd = nullptr;

bool InitD3D()
{
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1; sd.BufferDesc.Width = kWidth; sd.BufferDesc.Height = kHeight;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.OutputWindow = g_hwnd;
    sd.SampleDesc.Count = 4; sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE; sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                             D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, nullptr, &g_ctx))) return false;
    ID3D11Texture2D* back = nullptr;
    g_swap->GetBuffer(0, IID_PPV_ARGS(&back));
    D3D11_RENDER_TARGET_VIEW_DESC rtd{};
    rtd.Format = sd.BufferDesc.Format;
    rtd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMS;
    g_dev->CreateRenderTargetView(back, &rtd, &g_rtv);
    back->Release();

    ID3DBlob* vsb = nullptr, * psb = nullptr, * err = nullptr;
    if (FAILED(D3DCompile(kShader, std::strlen(kShader), nullptr, nullptr, nullptr, "VS", "vs_4_0", 0, 0, &vsb, &err))) return false;
    if (FAILED(D3DCompile(kShader, std::strlen(kShader), nullptr, nullptr, nullptr, "PS", "ps_4_0", 0, 0, &psb, &err))) return false;
    g_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &g_vs);
    g_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &g_ps);
    D3D11_INPUT_ELEMENT_DESC il[2] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    g_dev->CreateInputLayout(il, 2, vsb->GetBufferPointer(), vsb->GetBufferSize(), &g_layout);
    vsb->Release(); psb->Release(); if (err) err->Release();

    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(Vertex) * 400000; bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    g_dev->CreateBuffer(&bd, nullptr, &g_vb);
    bd.ByteWidth = 64; bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    g_dev->CreateBuffer(&bd, nullptr, &g_cb);
    return true;
}

void DrawBatch(const std::vector<Vertex>& v, const Mat4& vp)
{
    if (v.empty()) return;
    D3D11_MAPPED_SUBRESOURCE m{};
    g_ctx->Map(g_vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
    std::memcpy(m.pData, v.data(), std::min(v.size() * sizeof(Vertex), (size_t)sizeof(Vertex) * 400000));
    g_ctx->Unmap(g_vb, 0);
    g_ctx->Map(g_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
    Mat4 column_major = Transpose(vp);
    std::memcpy(m.pData, &column_major, sizeof(Mat4));
    g_ctx->Unmap(g_cb, 0);
    UINT stride = sizeof(Vertex), offset = 0;
    g_ctx->IASetVertexBuffers(0, 1, &g_vb, &stride, &offset);
    g_ctx->Draw((UINT)std::min(v.size(), (size_t)400000), 0);
}

bool CaptureBackbuffer(const char* path)
{
    ID3D11Texture2D* back = nullptr;
    if (FAILED(g_swap->GetBuffer(0, IID_PPV_ARGS(&back)))) return false;
    D3D11_TEXTURE2D_DESC d{}; back->GetDesc(&d);
    ID3D11Texture2D* resolveSrc = back;
    ID3D11Texture2D* resolved = nullptr;
    if (d.SampleDesc.Count > 1)
    {
        D3D11_TEXTURE2D_DESC rd = d;
        rd.SampleDesc.Count = 1; rd.SampleDesc.Quality = 0;
        rd.Usage = D3D11_USAGE_DEFAULT; rd.BindFlags = 0; rd.CPUAccessFlags = 0; rd.MiscFlags = 0;
        if (SUCCEEDED(g_dev->CreateTexture2D(&rd, nullptr, &resolved)))
        {
            g_ctx->ResolveSubresource(resolved, 0, back, 0, d.Format);
            resolveSrc = resolved;
            d.SampleDesc.Count = 1;
        }
    }
    d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; d.MiscFlags = 0;
    d.SampleDesc.Count = 1; d.SampleDesc.Quality = 0;
    ID3D11Texture2D* staging = nullptr;
    if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &staging)))
    {
        if (resolved) resolved->Release();
        back->Release();
        return false;
    }
    g_ctx->CopyResource(staging, resolveSrc);
    D3D11_MAPPED_SUBRESOURCE m{};
    bool ok = SUCCEEDED(g_ctx->Map(staging, 0, D3D11_MAP_READ, 0, &m));
    if (ok)
    {
        std::ofstream out(path, std::ios::binary);
        uint32_t row = ((d.Width * 4 + 3) / 4) * 4, size = row * d.Height;
        uint8_t fh[14] = {'B','M',0,0,0,0,0,0,0,0,54,0,0,0};
        uint32_t total = 54 + size; std::memcpy(fh + 2, &total, 4);
        uint8_t ih[40]{}; ih[0] = 40;
        uint32_t w = d.Width, h = d.Height; std::memcpy(ih + 4, &w, 4); std::memcpy(ih + 8, &h, 4);
        ih[12] = 1; ih[14] = 32; uint32_t img = size; std::memcpy(ih + 20, &img, 4);
        out.write((char*)fh, 14); out.write((char*)ih, 40);
        std::vector<uint8_t> pixels(size);
        for (uint32_t y = 0; y < d.Height; ++y)
        {
            const uint8_t* src = (const uint8_t*)m.pData + y * m.RowPitch;
            uint8_t* dst = pixels.data() + (d.Height - 1 - y) * row;
            for (uint32_t x = 0; x < d.Width; ++x)
            {
                // R8G8B8A8_UNORM backbuffer -> BGRA BMP, swap R/B.
                dst[x * 4 + 0] = src[x * 4 + 2];
                dst[x * 4 + 1] = src[x * 4 + 1];
                dst[x * 4 + 2] = src[x * 4 + 0];
                dst[x * 4 + 3] = 255;
            }
        }
        out.write((char*)pixels.data(), size);
        out.flush();
        g_ctx->Unmap(staging, 0);
    }
    staging->Release(); if (resolved) resolved->Release(); back->Release();
    return ok;
}

LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, msg, w, l);
}
}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int)
{
    int max_frames = 0;
    float atX = 3.0f, atY = 3.0f;
    std::string capture;
    LPWSTR* argv = nullptr; int argc = 0;
    argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; ++i)
    {
        std::wstring a(argv[i]);
        if (a == L"--frames" && i + 1 < argc) max_frames = _wtoi(argv[++i]);
        if (a == L"--at" && i + 2 < argc) { atX = (float)_wtof(argv[++i]); atY = (float)_wtof(argv[++i]); }
        if (a == L"--capture" && i + 1 < argc)
        {
            char buf[512]{}; WideCharToMultiByte(CP_UTF8, 0, argv[++i], -1, buf, sizeof(buf) - 1, nullptr, nullptr);
            capture = buf;
        }
    }
    if (argv) LocalFree(argv);

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc; wc.hInstance = inst; wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WanderingBlade3D";
    RegisterClassW(&wc);
    RECT r{0, 0, kWidth, kHeight};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    g_hwnd = CreateWindowW(wc.lpszClassName, L"WanderingBlade | HP 140  QI 60  HARD  CH 1  WARDENS 0/6",
                           WS_OVERLAPPEDWINDOW, 100, 80, r.right - r.left, r.bottom - r.top,
                           nullptr, nullptr, inst, nullptr);
    if (!g_hwnd || !InitD3D()) { MessageBoxW(nullptr, L"Direct3D 11 initialization failed", L"Wandering Blade", MB_OK); return 1; }
    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);

    Game game;
    game.player.x = atX; game.player.y = atY; game.player.z = TerrainH(atX, atY);
    bool artLoaded = LoadArtAsset(ExeDir() + "\\..\\art");
    g_artActive = artLoaded;
    std::printf("WanderingBlade art asset: %s\n", g_artInfo.c_str());
    g_ctx->IASetInputLayout(g_layout);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(g_vs, nullptr, 0);
    g_ctx->PSSetShader(g_ps, nullptr, 0);
    g_ctx->VSSetConstantBuffers(0, 1, &g_cb);
    g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
    D3D11_VIEWPORT vp{0, 0, (float)kWidth, (float)kHeight, 0, 1};
    g_ctx->RSSetViewports(1, &vp);

    LARGE_INTEGER freq{}, last{};
    QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&last);
    bool captured = false;
    MSG msg{};
    for (;;)
    {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT) goto done;
            TranslateMessage(&msg); DispatchMessageW(&msg);
        }
        LARGE_INTEGER now{}; QueryPerformanceCounter(&now);
        float dt = std::min(0.05f, (float)(now.QuadPart - last.QuadPart) / (float)freq.QuadPart);
        last = now;
        g_time += dt;
        game.Update(dt);
        Vec3 camEye = Add(game.player, Vec3{0, -15.0f, 11.5f});
        g_camPos = camEye;
        game.BuildWorld();
        game.BuildHud();
        BuildSkyDome(camEye);

        const float clear[4] = {0.06f, 0.08f, 0.11f, 1};
        if (game.frames == 1)
            std::printf("batches sky=%zu water=%zu solids=%zu\n", g_skyVerts.size(), g_waterVerts.size(), g_verts.size());
        g_ctx->ClearRenderTargetView(g_rtv, clear);
        // Third-person camera: behind and above the player, looking down the courtyard.
        // Third-person wuxia framing: lower and closer than the old overhead view.
        Vec3 eye = camEye;
        Mat4 view = LookAt(eye, Add(game.player, Vec3{0, 5.0f, 1.6f}), Vec3{0, 0, 1});
        Mat4 proj = Perspective(68.0f, (float)kWidth / kHeight, 0.1f, 800.0f);
        Mat4 vp3 = Mul(proj, view);
        // Sky dome, then solids, then water (+bridge last inside that batch).
        DrawBatch(g_skyVerts, vp3);
        DrawBatch(g_verts, vp3);
        DrawBatch(g_waterVerts, vp3);
        if (artLoaded && game.frames % 3 == 1)
            DrawArtAsset({game.player.x, game.player.y, game.player.z}, 1.7f, 3.14159265f, vp3);
        else if (artLoaded) DrawBatch(g_artVerts, vp3);
        DrawBatch(g_hud, ScreenSpace());
        g_swap->Present(1, 0);
        SetWindowTextA(g_hwnd, game.title);

        if (!captured && !capture.empty())
        {
            CaptureBackbuffer(capture.c_str());
            captured = true;
            if (max_frames == 0) break;
        }
        if (max_frames > 0 && game.frames >= max_frames) break;
    }
done:
    if (g_swap) g_swap->Release();
    if (g_rtv) g_rtv->Release();
    if (g_vb) g_vb->Release();
    if (g_cb) g_cb->Release();
    if (g_layout) g_layout->Release();
    if (g_vs) g_vs->Release();
    if (g_ps) g_ps->Release();
    if (g_ctx) g_ctx->Release();
    if (g_dev) g_dev->Release();
    return 0;
}
