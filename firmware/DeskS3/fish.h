// The Funkytown fish: a small 3D model (about 450 flat facets) that is lit, depth-sorted and
// drawn as filled triangles. Same model as the design demo.
#pragma once
#include <math.h>
#include <stdlib.h>
#include "canvas.h"

namespace fish {

struct Tri { uint16_t a, b, c; float h, s, l; bool two; };
struct ScreenTri { float x0, y0, x1, y1, x2, y2, z; uint16_t col; };

static const int MAXV = 400, MAXT = 520;
static float V[MAXV][3];
static Tri T[MAXT];
static int nv = 0, nt = 0;
static ScreenTri out[MAXT];
static int nout = 0;
static bool built = false;

static int vert(float x, float y, float z) {
  if (nv >= MAXV) return nv - 1;
  V[nv][0] = x; V[nv][1] = y; V[nv][2] = z;
  return nv++;
}
static void tri(int a, int b, int c, float h, float s, float l, bool two = false) {
  if (nt >= MAXT) return;
  T[nt++] = {(uint16_t)a, (uint16_t)b, (uint16_t)c, h, s, l, two};
}
static float H(float t) { return 0.05f + 0.31f * powf(sinf(M_PI * powf(t, 0.72f)), 0.85f); }
static float W(float t) { return H(t) * 0.48f; }

static void build() {
  if (built) return;
  built = true;
  const int N = 16, M = 12;
  int rings[N + 1][M];
  for (int i = 0; i <= N; i++) {
    float t = (float)i / N, x = -1 + 2 * t;
    for (int j = 0; j < M; j++) {
      float a = (float)j / M * 2 * M_PI;
      rings[i][j] = vert(x, H(t) * cosf(a), W(t) * sinf(a));
    }
  }
  const float back[3] = {205, 12, 34}, side[3] = {200, 9, 62}, belly[3] = {45, 14, 86}, band[3] = {210, 18, 17};
  for (int i = 0; i < N; i++) {
    float t = (i + 0.5f) / N;
    for (int j = 0; j < M; j++) {
      int j2 = (j + 1) % M;
      float top = cosf((j + 0.5f) / M * 2 * M_PI);
      float col[3];
      const float *o = top > 0 ? back : belly;
      float k = fabsf(top);
      for (int q = 0; q < 3; q++) col[q] = side[q] + (o[q] - side[q]) * k;
      if (top > 0.15f && t > 0.22f && t < 0.86f && sinf(t * M_PI * 8.5f) > 0.25f)
        for (int q = 0; q < 3; q++) col[q] = col[q] + (band[q] - col[q]) * 0.85f;
      if (t > 0.86f) { col[0] = col[0] * 0.6f + 200 * 0.4f; col[1] = col[1] * 0.6f + 10 * 0.4f; col[2] = col[2] * 0.6f + 50 * 0.4f; }
      tri(rings[i][j], rings[i + 1][j], rings[i + 1][j2], col[0], col[1], col[2]);
      tri(rings[i][j], rings[i + 1][j2], rings[i][j2], col[0], col[1], col[2]);
    }
  }
  int nose = vert(1.04f, 0, 0), tailP = vert(-1.02f, 0, 0);
  for (int j = 0; j < M; j++) {
    tri(rings[N][j], nose, rings[N][(j + 1) % M], 200, 10, 46);
    tri(rings[0][j], rings[0][(j + 1) % M], tailP, 205, 10, 40);
  }
  // forked tail
  int bt = vert(-1.0f, 0.06f, 0), bb = vert(-1.0f, -0.06f, 0), ut = vert(-1.42f, 0.36f, 0), nt_ = vert(-1.24f, 0, 0), lt = vert(-1.42f, -0.34f, 0);
  tri(bt, ut, nt_, 205, 10, 44, true); tri(bt, nt_, bb, 205, 10, 44, true); tri(bb, nt_, lt, 205, 10, 44, true);
  // dorsal fin
  int d1 = vert(-0.1f, H(0.45f) - 0.01f, 0), d2 = vert(0.38f, H(0.69f) - 0.01f, 0);
  int d3 = vert(-0.02f, H(0.45f) + 0.24f, 0), d4 = vert(0.22f, H(0.6f) + 0.13f, 0);
  tri(d1, d3, d4, 205, 10, 44, true); tri(d1, d4, d2, 205, 10, 44, true);
  for (int sgn = -1; sgn <= 1; sgn += 2) {
    float w = W(0.75f);
    int p1 = vert(0.46f, -0.06f, sgn * w), p2 = vert(0.30f, -0.18f, sgn * (w + 0.20f)), p3 = vert(0.40f, -0.20f, sgn * (w + 0.08f));
    tri(p1, p2, p3, 200, 10, 60, true);
    int q1 = vert(0.05f, -H(0.52f) + 0.02f, sgn * 0.04f), q2 = vert(-0.12f, -H(0.45f) - 0.14f, sgn * 0.14f), q3 = vert(-0.02f, -H(0.5f) - 0.04f, sgn * 0.06f);
    tri(q1, q2, q3, 200, 10, 58, true);
    // eye: pale ring, dark pupil
    float ex = 0.76f, ey = 0.06f, ez = sgn * (W(0.88f) + 0.012f);
    const float rads[2] = {0.058f, 0.036f}, ls[2] = {80, 6}, dzs[2] = {0, 0.006f};
    for (int e = 0; e < 2; e++) {
      int c = vert(ex, ey, ez + sgn * dzs[e]);
      for (int k = 0; k < 8; k++) {
        float a1 = k / 8.0f * 2 * M_PI, a2 = (k + 1) / 8.0f * 2 * M_PI;
        int va = vert(ex + rads[e] * cosf(a1), ey + rads[e] * sinf(a1), ez + sgn * dzs[e]);
        int vb = vert(ex + rads[e] * cosf(a2), ey + rads[e] * sinf(a2), ez + sgn * dzs[e]);
        tri(c, va, vb, e ? 0 : 45, e ? 0 : 25, ls[e], true);
      }
    }
  }
  // every body facet faces outward (so the far side gets hidden)
  for (int i = 0; i < nt; i++) {
    Tri &f = T[i];
    if (f.two) continue;
    float *A = V[f.a], *B = V[f.b], *C = V[f.c];
    float u[3] = {B[0] - A[0], B[1] - A[1], B[2] - A[2]}, w[3] = {C[0] - A[0], C[1] - A[1], C[2] - A[2]};
    float n[3] = {u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
    float cx = (A[0] + B[0] + C[0]) / 3, cy = (A[1] + B[1] + C[1]) / 3, cz = (A[2] + B[2] + C[2]) / 3;
    float ox = cx - fmaxf(-0.95f, fminf(0.95f, cx));
    if (n[0] * ox + n[1] * cy + n[2] * cz < 0) { uint16_t t = f.b; f.b = f.c; f.c = t; }
  }
}

static uint16_t hsl565(float h, float s, float l) {
  s /= 100; l /= 100;
  float c = (1 - fabsf(2 * l - 1)) * s, hp = fmodf(h, 360) / 60, x = c * (1 - fabsf(fmodf(hp, 2) - 1));
  float r = 0, g = 0, b = 0;
  if (hp < 1) { r = c; g = x; } else if (hp < 2) { r = x; g = c; } else if (hp < 3) { g = c; b = x; }
  else if (hp < 4) { g = x; b = c; } else if (hp < 5) { r = x; b = c; } else { r = c; b = x; }
  float m = l - c / 2;
  return rgb((uint8_t)fminf(255, (r + m) * 255), (uint8_t)fminf(255, (g + m) * 255), (uint8_t)fminf(255, (b + m) * 255));
}

static int cmpZ(const void *a, const void *b) {
  float za = ((const ScreenTri *)a)->z, zb = ((const ScreenTri *)b)->z;
  return za < zb ? -1 : za > zb ? 1 : 0;
}

// Work out the facets for this frame. spin in radians; tiltDeg = how far we look down on it;
// persp 0 (flat) .. 1 (strong). Coordinates are relative to the fish's centre.
static void project(float spin, float tiltDeg, float persp) {
  build();
  static float P[MAXV][5];
  float cyw = cosf(spin), syw = sinf(spin);
  float tilt = tiltDeg * M_PI / 180, ct = cosf(tilt), st = sinf(tilt);
  float cam = 6.5f - 5 * persp;
  for (int i = 0; i < nv; i++) {
    float x = V[i][0], y = V[i][1], z = V[i][2];
    float x1 = x * cyw + z * syw, z1 = -x * syw + z * cyw;
    float y2 = y * ct - z1 * st, z2 = y * st + z1 * ct;
    float k = cam / (cam - z2);
    P[i][0] = x1 * 60 * k; P[i][1] = -y2 * 60 * k; P[i][2] = z2; P[i][3] = x1; P[i][4] = y2;
  }
  const float L[3] = {-0.35f / 1.0007f, 0.75f / 1.0007f, 0.56f / 1.0007f};
  nout = 0;
  for (int i = 0; i < nt; i++) {
    const Tri &f = T[i];
    float *A = P[f.a], *B = P[f.b], *C = P[f.c];
    float ux = B[3] - A[3], uy = B[4] - A[4], uz = B[2] - A[2];
    float vx = C[3] - A[3], vy = C[4] - A[4], vz = C[2] - A[2];
    float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
    float nl = sqrtf(nx * nx + ny * ny + nz * nz);
    if (nl < 1e-9f) continue;
    nx /= nl; ny /= nl; nz /= nl;
    if (!f.two && nz < 0) continue;
    float d = nx * L[0] + ny * L[1] + nz * L[2];
    if (f.two) d = fabsf(d);
    float zc = (A[2] + B[2] + C[2]) / 3;
    float depth = 0.72f + 0.28f * fmaxf(0, fminf(1, (zc + 1.2f) / 2.4f));
    float rz = 2 * d * nz - L[2];
    float shine = f.two ? 0 : powf(fmaxf(0, rz), 14) * 22;
    float lit = (0.34f + 0.66f * fmaxf(0, d)) * depth;
    ScreenTri &o = out[nout++];
    o.x0 = A[0]; o.y0 = A[1]; o.x1 = B[0]; o.y1 = B[1]; o.x2 = C[0]; o.y2 = C[1]; o.z = zc;
    o.col = hsl565(f.h, f.s, fminf(97, f.l * lit + 3 + shine));
  }
  qsort(out, nout, sizeof(ScreenTri), cmpZ);
}

static void draw(Canvas &c, float cx, float cy) {
  for (int i = 0; i < nout; i++) {
    const ScreenTri &t = out[i];
    c.fillTri(cx + t.x0, cy + t.y0, cx + t.x1, cy + t.y1, cx + t.x2, cy + t.y2, t.col, 0.9f);
  }
}

}  // namespace fish
