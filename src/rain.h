// Дождь: добавляется к любому времени года или идёт один. Капли разбиваются о верхний край окон,
// стекают по окну струйками и нигде не скапливаются.
static const int MAX_RUN = 240, MAX_SPL = 500;
struct Run { HWND h; float x, y, len, end, ph, fade, sp; };  // струйка; координаты относительно окна
struct Spl { float x, y, vx, vy, life; };                    // брызги
static Run g_run[MAX_RUN]; static int g_nRun;
static Spl g_spl[MAX_SPL]; static int g_nSpl;
static float g_rainSlope;                                    // наклон капель от ветра

static void addSplash(float x, float y, float vx, float vy, float life) {
    if (g_nSpl < MAX_SPL) g_spl[g_nSpl++] = { x, y, vx, vy, life };
}
static void splash(float x, float y) {
    for (int i = 1 + (int)(rnd() % 3); i > 0; i--) addSplash(x, y - 1, srnd() * 75 * g_scale, -(45 + frnd() * 110) * g_scale, 0.16f + frnd() * 0.2f);
}
static void addRun(Ent& e, float x) {
    float w = (float)(e.r - e.l), pad = 6 * g_scale;
    if (g_nRun >= MAX_RUN || e.wet >= w / (16 * g_scale) || rnd() % 100 >= 30) return;
    g_run[g_nRun++] = { e.h, clampf(x - e.l, pad, w - pad), 0, 0, (50 + frnd() * frnd() * 420) * g_scale, frnd() * 6.283f, 1, (45 + frnd() * 95) * g_scale };
    e.wet++;
}

// Стряхнуть воду с окна.
static void shedWater(const Ent& e) {
    for (int i = 0; i < g_nRun;) {
        if (g_run[i].h != e.h) { i++; continue; }
        for (int k = 0; k < 4; k++) addSplash(e.l + g_run[i].x, e.t + g_run[i].y - frnd() * g_run[i].len, srnd() * 320, -frnd() * 300, 0.5f + frnd() * 0.6f);
        g_run[i] = g_run[--g_nRun];
    }
}

static void simulateRain(float dt, float wind, const int* plat, int np) {
    for (int i = 0; i < g_nEnt; i++) g_ent[i].wet = 0;
    for (int i = 0; i < g_nRun;) {
        Run& r = g_run[i]; int k = 0;
        while (k < g_nEnt && g_ent[k].h != r.h) k++;
        if (k == g_nEnt || g_ent[k].hidden || r.fade <= 0 || r.x > g_ent[k].r - g_ent[k].l - 3) { r = g_run[--g_nRun]; continue; }
        Ent& e = g_ent[k]; float bottom = (float)(e.b - e.t) - 3;
        if (r.y >= bottom) {                                       // дошла до низа окна и капнула
            addSplash(e.l + r.x, (float)e.b, 0, 30, 1.3f); r = g_run[--g_nRun]; continue;
        }
        if (r.y < r.end) { r.ph += dt * 2.6f; r.y += r.sp * (0.2f + 0.8f * fmaxf(0, sinf(r.ph))) * dt; r.len = fminf(r.y, 90 * g_scale); }
        else r.fade -= dt * 0.9f;
        e.wet++; i++;
    }

    float t = g_intensity / 100.0f, v = g_speed / 100.0f;
    float fall = (650 + 1300 * v) * g_scale, vx = wind * 0.7f;
    g_rainSlope = vx / fall;
    for (int k = 0; k < g_nMon; k++) {
        Mon& m = g_mon[k];
        if (m.off) continue;
        int want = g_rain ? (int)(m.nd * (0.05f + 0.95f * t * sqrtf(t))) : 0;
        float W = (float)(m.r - m.l);
        for (int i = 0; i < m.nd; i++) {
            Drop& d = m.d[i];
            if (!d.on) {
                if (i >= want) continue;
                d = { m.l + frnd() * W, m.t - frnd() * (m.b - m.t), 0.82f + frnd() * 0.36f, 1 };
            }
            float y0 = d.y; bool landed = false;
            d.y += fall * d.k * dt; d.x += vx * dt;
            if (d.x < m.l) d.x += W; else if (d.x >= m.r) d.x -= W;
            if (d.y > m.t) for (int p = 0; p < np; p++) {
                Ent& e = g_ent[plat[p]];
                if (d.x < e.l || d.x >= e.r || y0 >= e.t || d.y < e.t - WINDOW_MAX * g_scale) continue;
                int c = (int)(d.x - e.l) / CW; float top = e.t - (e.H && c < e.n ? e.H[c] : 0);
                if (y0 >= top || d.y < top || rnd() % 100 >= 45 || !visibleAt(plat[p], (int)d.x)) continue;
                splash(d.x, top); addRun(e, d.x); landed = true; break;
            }
            if (!landed) {
                int c = imin((int)(d.x - m.l) / CW, m.n - 1); float top = m.floorY - m.H[c];
                if (d.y >= top) { landed = true; if (rnd() & 1) splash(d.x, top); }
            }
            if (landed) { if (i < want) d = { m.l + frnd() * W, m.t - frnd() * 60, d.k, 1 }; else d.on = 0; }
        }
    }
    for (int i = 0; i < g_nSpl;) {
        Spl& s = g_spl[i];
        s.life -= dt; s.vy += 900 * g_scale * dt; s.x += s.vx * dt; s.y += s.vy * dt;
        if (s.life <= 0) s = g_spl[--g_nSpl]; else i++;
    }
}

// ---------- отрисовка ----------
static inline void blend(int x, int y, uint32_t color, float a) {   // color непрозрачный, a: 0..1
    uint32_t c = mul(color, (uint32_t)(a * 256)), al = c >> 24, &d = g_px[y * g_bw + x];
    d = d ? c + mul(d, 256 - al - (al >> 7)) : c;
}
static void dirty(int x0, int y0, int x1, int y1) { g_dirty[g_nDirty++] = { (int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1 }; }

static void drawStreak(float x, float y, float len, float alpha, int W, int H) {
    int th = imax(1, (int)(g_scale + 0.3f)), yb = (int)y, n = (int)len;
    int y0 = imax(0, yb - n), y1 = imin(H, yb + 1);
    float xe = x - g_rainSlope * n;
    int x0 = imax(0, (int)floorf(fminf(x, xe))), x1 = imin(W, (int)floorf(fmaxf(x, xe)) + th + 1);
    if (x0 >= x1 || y0 >= y1 || g_nDirty >= MAX_DIRTY) return;
    for (int py = y0; py < y1; py++) {
        int i = yb - py; float a = alpha * (1 - (float)i / (n + 1)), fx = x - g_rainSlope * i; int ix = (int)floorf(fx); float fr = fx - ix;
        for (int q = 0; q <= th; q++) {
            float w = q == 0 ? 1 - fr : q == th ? fr : 1;
            if (ix + q >= x0 && ix + q < x1) blend(ix + q, py, 0xFF86AEDC, a * w);
        }
    }
    dirty(x0, y0, x1, y1);
}

// Капля: светлая середина, тёмный край — видна на любом фоне.
static void drawBead(float cx, float cy, float rx, float ry, float alpha, int W, int H) {
    int x0 = imax(0, (int)(cx - rx - 1)), x1 = imin(W, (int)(cx + rx + 2)), y0 = imax(0, (int)(cy - ry - 1)), y1 = imin(H, (int)(cy + ry + 2));
    if (x0 >= x1 || y0 >= y1 || g_nDirty >= MAX_DIRTY) return;
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
        float dx = (x + 0.5f - cx) / rx, dy = (y + 0.5f - cy) / ry, d = hypotf(dx, dy), cov = clampf((1 - d) * rx + 0.5f, 0, 1);
        if (cov <= 0) continue;
        blend(x, y, 0xFF5C86BE, cov * alpha * 0.8f);
        float hi = clampf(1.15f - hypotf(dx + 0.25f, dy + 0.3f) * 1.5f, 0, 1);
        if (hi > 0) blend(x, y, 0xFFF2F8FF, hi * cov * alpha * 0.95f);
    }
    dirty(x0, y0, x1, y1);
}

static void drawRuns(const Mon& m, int W, int H) {
    for (int i = 0; i < g_nRun; i++) {
        const Run& r = g_run[i]; int k = 0;
        while (k < g_nEnt && g_ent[k].h != r.h) k++;
        if (k == g_nEnt || g_ent[k].hidden) continue;
        const Ent& e = g_ent[k];
        float bx = e.l + r.x - m.l; int top = e.t - m.t, head = top + (int)r.y, y0 = imax(0, head - (int)r.len), y1 = imin(H, head + 1);
        int x0 = imax(0, (int)bx - 4), x1 = imin(W, (int)bx + 6);
        if (x0 >= x1 || y0 >= y1 || g_nDirty >= MAX_DIRTY) continue;
        static int cov[MAX_ENT][2]; int nc = 0;                    // какие части струйки закрыты окнами, лежащими выше
        for (int j = 0; j < k; j++) { const Ent& o = g_ent[j]; if (!o.hidden && e.l + r.x + 3 >= o.l && e.l + r.x - 3 < o.r) { cov[nc][0] = o.t - m.t; cov[nc++][1] = o.b - m.t; } }
        auto open = [&](int y) { for (int c = 0; c < nc; c++) if (y >= cov[c][0] && y < cov[c][1]) return false; return true; };
        auto path = [&](int y) { return bx + 1.6f * g_scale * sinf((y - top) * 0.055f / g_scale + r.x); };
        for (int y = y0; y < y1; y++) if (open(y)) {
            float a = r.fade * (1 - (head - y) / (r.len + 1)); int x = (int)path(y);
            if (x - 1 >= x0) blend(x - 1, y, 0xFF3C639C, a * 0.4f);
            if (x >= x0 && x < x1) blend(x, y, 0xFFC4DCF6, a * 0.6f);
            if (x + 1 >= x0 && x + 1 < x1) blend(x + 1, y, 0xFF6C94C8, a * 0.45f);
        }
        dirty(x0, y0, x1, y1);
        if (open(head) && open(head + (int)(3 * g_scale))) drawBead(path(head) + 0.5f, (float)head, 2.3f * g_scale, 3.3f * g_scale, r.fade, W, H);
    }
}

static void drawRain(const Mon& m, float vis, int W, int H) {
    drawRuns(m, W, H);
    float len = (24 + 32 * g_speed / 100.0f) * g_scale;
    if (vis > 0) for (int i = 0; i < m.nd; i++) { const Drop& d = m.d[i]; if (d.on && d.y > m.t) drawStreak(d.x - m.l, fminf(d.y, m.floorY - 1) - m.t, len * d.k, (0.62f + 0.33f * (i & 3) / 3) * vis, W, H); }
    for (int i = 0; i < g_nSpl; i++) { const Spl& s = g_spl[i]; if (s.y < m.floorY) drawBead(s.x - m.l, s.y - m.t, 1.2f * g_scale, 1.2f * g_scale, clampf(s.life * 8, 0, 1), W, H); }
}
