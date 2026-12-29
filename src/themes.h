// Времена года: что падает и из чего складывается «сугроб».
enum { TH_WINTER, TH_SPRING, TH_SUMMER, TH_AUTUMN, TH_N };
static const int KINDS = 7;

struct Theme {
    float count, fall, sway;      // множители количества, скорости падения и покачивания
    float r[KINDS];               // радиусы видов частиц, px
    uint8_t pick[16];             // как часто встречается каждый вид
    uint8_t debris;               // сколько первых видов годится для разлетающихся частиц
};
static const Theme THEMES[TH_N] = {
    { 1.00f, 1.00f, 1.0f, { 1.0f, 1.5f, 2.0f, 2.6f, 3.2f, 5.2f, 7.0f }, { 0,0,0,0,1,1,1,1,1,2,2,2,3,3,4,5 }, 4 },
    { 0.55f, 0.80f, 2.6f, { 4.2f, 5.0f, 5.8f, 6.6f, 5.0f, 6.5f, 8.0f }, { 0,0,0,1,1,1,1,2,2,2,3,3,4,4,5,6 }, 5 },
    { 0.45f, 0.80f, 2.0f, { 5.0f, 6.0f, 5.5f, 7.0f, 4.6f, 5.2f, 3.8f }, { 0,0,0,1,1,1,2,2,2,3,3,4,4,5,5,6 }, 6 },
    { 0.42f, 0.90f, 3.0f, { 6.0f, 7.0f, 6.0f, 8.5f, 8.0f, 9.0f, 7.0f }, { 0,0,1,1,1,2,2,3,3,3,4,4,5,5,6,6 }, 7 },
};
static const Theme* g_th = &THEMES[0];

struct Sprite { int size; float o; uint32_t* px; };
static Sprite g_spr[KINDS];
static int g_frames = 1, g_ph = 4;    // кадры вращения и доли пикселя по каждой оси
static uint32_t* g_tex;               // узор кучи из лепестков или листьев
static const int TEX_W = 256, TEX_H = 64;

static float segDist(float px, float py, float ax, float ay, float bx, float by) {
    float dx = bx - ax, dy = by - ay;
    float t = clampf(((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy), 0, 1);
    return hypotf(px - ax - t * dx, py - ay - t * dy);
}

struct RGBf { float r, g, b; };
static RGBf mix(RGBf a, RGBf b, float t) { return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t }; }

// --- фигуры в координатах -1..1, острый конец смотрит вправо ---
static bool petal(float x, float y, RGBf tip, RGBf& c) {
    if (x < -1 || x > 1) return false;
    float w = 0.68f * sqrtf(1 - x * x) * (0.72f + 0.36f * x);
    if (fabsf(y) > w || (x > 0.66f && fabsf(y) < (x - 0.66f) * 0.75f)) return false;     // выемка на конце
    c = mix({ 226, 96, 144 }, tip, clampf((x + 1) * 0.85f, 0, 1));
    if (fabsf(y) < 0.05f && x < 0.3f) c = mix(c, { 226, 96, 144 }, 0.35f);
    return true;
}
static bool ovalLeaf(float x, float y, RGBf body, RGBf& c) {
    RGBf dark = mix(body, { 70, 40, 20 }, 0.45f);
    if (x < -0.8f && x > -1.25f && fabsf(y) < 0.08f) { c = dark; return true; }
    if (x < -0.9f || x > 1) return false;
    float t = (x + 0.9f) / 1.9f, w = 0.52f * powf(sinf(3.14159f * powf(t, 0.8f)), 0.85f);
    if (fabsf(y) > w) return false;
    c = mix(body, { 255, 240, 190 }, clampf(0.18f - y * 0.35f, 0, 0.4f));
    float v = fmodf(x - fabsf(y) * 0.9f + 4, 0.42f);
    if (fabsf(y) < 0.06f) c = mix(c, dark, 0.75f); else if (v < 0.07f) c = mix(c, dark, 0.28f);
    return true;
}
static bool maple(float x, float y, RGBf body, RGBf& c) {
    static const float L[5][2] = { { 0, 1.0f }, { 0.87f, 0.94f }, { -0.87f, 0.94f }, { 1.85f, 0.66f }, { -1.85f, 0.66f } };
    RGBf dark = mix(body, { 80, 25, 10 }, 0.5f);
    if (x < 0 && x > -1.15f && fabsf(y) < 0.07f) { c = dark; return true; }
    bool in = hypotf(x, y) < 0.33f, vein = false;
    for (auto& l : L) {
        float p = x * cosf(l[0]) + y * sinf(l[0]), q = fabsf(-x * sinf(l[0]) + y * cosf(l[0]));
        if (p < 0 || p > l[1]) continue;
        float t = p / l[1], w = 0.30f * (1 - t) * (1 + 0.9f * t) + 0.07f * (t > 0.45f && t < 0.72f);   // зубчики
        if (q < w) { in = true; if (q < 0.045f) vein = true; }
    }
    if (!in) return false;
    c = mix(mix(body, { 255, 226, 120 }, 0.25f), body, clampf(hypotf(x, y) * 1.3f, 0, 1));
    if (vein) c = mix(c, dark, 0.5f);
    return true;
}
static bool flower(float x, float y, int n, float inner, float core, RGBf body, RGBf mid, RGBf& c) {
    float d = hypotf(x, y);
    if (d > 1) return false;
    if (d < core) { c = mid; return true; }
    float k = fabsf(cosf(atan2f(y, x) * n * 0.5f));
    if (d > inner + (1 - inner) * sqrtf(k)) return false;
    c = mix(mix(body, { 40, 40, 70 }, 0.25f), body, clampf(k * 1.6f, 0, 1) * clampf(d * 1.5f, 0, 1));
    return true;
}
static bool ladybug(float x, float y, RGBf& c) {
    if (hypotf(x, y) > 1) return false;
    bool black = x > 0.55f || fabsf(y) < 0.08f || hypotf(x - 0.1f, fabsf(y) - 0.5f) < 0.2f || hypotf(x + 0.5f, fabsf(y) - 0.38f) < 0.18f;
    c = black ? RGBf{ 30, 24, 28 } : RGBf{ 226, 44, 36 };
    return true;
}

static bool shape(int th, int k, float x, float y, RGBf& c) {
    if (th == TH_SPRING) {
        static const RGBf P[5] = { { 255, 206, 222 }, { 255, 222, 232 }, { 255, 190, 212 }, { 255, 232, 240 }, { 250, 170, 200 } };
        return k < 5 ? petal(x, y, P[k], c) : flower(x, y, 5, 0.38f, 0.2f, { 255, 208, 224 }, { 214, 70, 120 }, c);
    }
    if (th == TH_SUMMER) switch (k) {
        case 0: return ovalLeaf(x, y, { 84, 164, 62 }, c);
        case 1: return ovalLeaf(x, y, { 138, 196, 74 }, c);
        case 2: case 3: return flower(x, y, 10, 0.42f, 0.34f, { 255, 255, 255 }, { 255, 196, 38 }, c);
        case 4: return flower(x, y, 5, 0.5f, 0.25f, { 255, 218, 54 }, { 224, 150, 24 }, c);
        case 5: return flower(x, y, 8, 0.4f, 0.26f, { 104, 142, 255 }, { 60, 52, 160 }, c);
        default: return ladybug(x, y, c);
    }
    switch (k) {
        case 0: return ovalLeaf(x, y, { 244, 188, 44 }, c);
        case 1: return ovalLeaf(x, y, { 234, 122, 32 }, c);
        case 2: return ovalLeaf(x, y, { 204, 54, 36 }, c);
        case 3: return maple(x, y, { 238, 118, 30 }, c);
        case 4: return maple(x, y, { 208, 46, 34 }, c);
        case 5: return maple(x, y, { 246, 184, 40 }, c);
        default: return ovalLeaf(x, y, { 172, 98, 44 }, c);
    }
}

// Цвет пикселя повёрнутой и «наклонённой» фигуры, со сглаживанием n x n.
static uint32_t sample(int th, int k, float dx, float dy, float r, float cs, float sn, float squash, int n, float light) {
    float R = 0, G = 0, B = 0; int hit = 0;
    for (int j = 0; j < n; j++) for (int i = 0; i < n; i++) {
        float px = (dx + (i + 0.5f) / n) / r, py = (dy + (j + 0.5f) / n) / r; RGBf c;
        if (shape(th, k, px * cs + py * sn, (py * cs - px * sn) / squash, c)) { R += c.r; G += c.g; B += c.b; hit++; }
    }
    if (!hit) return 0;
    float q = light / (n * n);
    return (uint32_t)(255 * hit / (n * n)) << 24 | (uint32_t)(R * q) << 16 | (uint32_t)(G * q) << 8 | (uint32_t)(B * q);
}

static uint32_t snowPixel(int k, float r, float dx, float dy) {
    float d;
    if (k >= 5) {
        d = 1e9f;
        for (int a = 0; a < 6; a++) {
            float an = a * 1.0471976f + 0.5235988f, c = cosf(an), n = sinf(an);
            d = fminf(d, segDist(dx, dy, 0, 0, c * r, n * r));
            for (int b = -1; b <= 1; b += 2) {
                float a2 = an + b * 1.0471976f, m = r * 0.52f, l = r * 0.34f;
                d = fminf(d, segDist(dx, dy, c * m, n * m, c * m + cosf(a2) * l, n * m + sinf(a2) * l));
            }
        }
        d -= 0.45f * g_scale;
    } else d = hypotf(dx, dy) - r;
    float core = clampf(0.5f - d, 0, 1) * (k == 0 ? 0.75f : 0.95f);
    // лёгкий голубоватый ореол, чтобы снег был виден и на белом фоне
    float halo = clampf(1 - d / (1.6f * g_scale), 0, 1) * 0.30f * (1 - core);
    int a8 = (int)((core + halo) * 255 + 0.5f);
    int R = (int)(core * 255 + halo * 105 + 0.5f), G = (int)(core * 255 + halo * 135 + 0.5f), B = (int)(core * 255 + halo * 185 + 0.5f);
    return (uint32_t)a8 << 24 | imin(R, a8) << 16 | imin(G, a8) << 8 | imin(B, a8);
}

static void buildTheme(int th) {
    g_th = &THEMES[th];
    bool snow = th == TH_WINTER;
    g_frames = snow ? 1 : 12; g_ph = snow ? 4 : 2;
    for (int k = 0; k < KINDS; k++) {
        float r = g_th->r[k] * g_scale, o = snow ? r + 2 : r * 1.27f + 1;
        int s = (int)ceilf(2 * o) + 1;
        free(g_spr[k].px);
        g_spr[k] = { s, o, (uint32_t*)malloc(s * s * 4 * g_frames * g_ph * g_ph) };
        uint32_t* out = g_spr[k].px;
        for (int f = 0; f < g_frames; f++) for (int p = 0; p < g_ph * g_ph; p++) {
            float cx = o + (p % g_ph) / (float)g_ph, cy = o + (p / g_ph) / (float)g_ph;
            float a = f * 6.2831853f / g_frames, q = 0.70f + 0.30f * cosf(2 * a + 0.6f);   // наклон меняется вместе с поворотом
            for (int y = 0; y < s; y++) for (int x = 0; x < s; x++)
                *out++ = snow ? snowPixel(k, r, x + 0.5f - cx, y + 0.5f - cy) : sample(th, k, x - cx, y - cy, r, cosf(a), sinf(a), q, 3, 1);
        }
    }
    free(g_tex); g_tex = nullptr;
    if (snow) return;
    g_tex = (uint32_t*)malloc(TEX_W * TEX_H * 4);
    static const uint32_t BASE[TH_N] = { 0, 0xFFD98AA8, 0xFF4C8038, 0xFF9C5220 };
    for (int i = 0; i < TEX_W * TEX_H; i++) g_tex[i] = BASE[th];
    const int N = 620;
    for (int i = 0; i < N; i++) {
        int k = g_th->pick[rnd() & 15]; float r = g_th->r[k] * g_scale, a = frnd() * 6.283f, q = 0.6f + frnd() * 0.4f, R = r * 1.27f + 1;
        float cx = frnd() * TEX_W, cy = frnd() * TEX_H, light = 0.74f + 0.26f * i / N;     // нижние слои темнее
        for (int y = imax(0, (int)(cy - R)); y < imin(TEX_H, (int)(cy + R) + 1); y++) for (int x = (int)floorf(cx - R); x < (int)(cx + R) + 1; x++) {
            uint32_t c = sample(th, k, x - cx, y - cy, r, cosf(a), sinf(a), q, 2, light), &d = g_tex[y * TEX_W + (x & (TEX_W - 1))];
            if (c) d = 0xFF000000 | (c + mul(d, 256 - (c >> 24) - (c >> 31)));
        }
    }
}
