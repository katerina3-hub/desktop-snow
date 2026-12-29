// Снег на рабочем столе. Чистый Win32 без сторонних библиотек.
//
// Устройство:
//  - поток интерфейса: значок в трее и окно с ползунком;
//  - рабочий поток: физика и отрисовка. На каждый монитор одно прозрачное окно,
//    пропускающее клики. Буфер кадра один на все мониторы: система копирует его
//    содержимое при UpdateLayeredWindow, поэтому второй держать незачем.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <shellapi.h>
#include <objidl.h>
#include <taskschd.h>
#include <dwmapi.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <initializer_list>
#include <algorithm>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
#include "version.gen.h"                // номер сборки и репозиторий, создаёт build.ps1

// ---------- настройки поведения ----------
static const int   CW            = 2;     // ширина столбика сугроба, px
static const float FLOOR_MAX     = 26;    // толщина снега внизу экрана, px (при 100% масштабе)
static const float WINDOW_MAX    = 15;    // толщина снега на окнах, px
static const float BRUSH         = 20;    // радиус «метлы» курсора, px
static const int   MAX_FLAKES    = 2000;  // снежинок на монитор 1920x1080 во вьюгу
static const int   MAX_DEBRIS    = 1200;  // разлетающиеся частицы
static const int   MAX_DROPS     = 1000;  // капель дождя на монитор 1920x1080 в ливень
static const int   MAX_ENT       = 96;
static const int   MAX_MON       = 8;

// ---------- общее состояние двух потоков ----------
static volatile LONG g_intensity = 35;    // 0..100, только количество снежинок
static volatile LONG g_speed = 40;        // 0..100, скорость падения и ветер
static volatile LONG g_transp = 0;        // прозрачность падающего снега, 0..100 % (на лежащий не влияет)
static volatile LONG g_theme = 0, g_nocap = 0;         // время года; скрывать от захвата экрана
static volatile LONG g_autoupd = 1;       // обновляться автоматически
static volatile LONG g_rain = 0, g_season = 1;         // идёт дождь; падает то, что положено времени года (хотя бы одно включено)
static volatile LONG g_pile = 1;          // копить снег на панели задач / внизу экрана
static volatile LONG g_paused = 0, g_eco = 0, g_quit = 0, g_dropAll = 0;
static HANDLE   g_wake;
static HINSTANCE g_inst;
static float    g_scale = 1;
#ifdef SNOW_TEST                          // тестовая сборка не пересекается с рабочей копией
#define APP L"DesktopSnowTest"
#else
#define APP L"DesktopSnow"
#endif
static const wchar_t* OVERLAY_CLASS = APP L"Overlay";
static const wchar_t* MAIN_CLASS    = APP L"Main";
static const wchar_t* UI_CLASS      = APP L"Ui";
static const wchar_t* TASK_NAME     = APP;

static inline float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static inline int   imin(int a, int b) { return a < b ? a : b; }
static inline int   imax(int a, int b) { return a > b ? a : b; }

static uint32_t g_rng = 2463534242u;
static inline uint32_t rnd() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5; return g_rng; }
static inline float frnd() { return (rnd() >> 8) * (1.0f / 16777216.0f); }
static inline float srnd() { return frnd() * 2 - 1; }

static inline uint32_t mul(uint32_t c, uint32_t f) { // f: 0..256
    return (((c & 0xFF00FF) * f >> 8) & 0xFF00FF) | (((c >> 8 & 0xFF00FF) * f) & 0xFF00FF00);
}

#include "themes.h"
// ---------- кадр ----------
static HDC g_dc; static HBITMAP g_bmp; static uint32_t* g_px; static int g_bw, g_bh;
struct Dirty { int16_t x0, y0, x1, y1; };
static const int MAX_DIRTY = (MAX_FLAKES + MAX_DROPS) * 5 + MAX_DEBRIS + MAX_ENT + 7000;
static Dirty* g_dirty; static int g_nDirty;

static void drawSprite(int kind, float fx, float fy, int frame, uint32_t fade, int W, int H) {
    const Sprite& sp = g_spr[kind];
    fx -= sp.o; fy -= sp.o;
    int ix = (int)floorf(fx), iy = (int)floorf(fy);
    int x0 = imax(ix, 0), y0 = imax(iy, 0), x1 = imin(ix + sp.size, W), y1 = imin(iy + sp.size, H);
    if (x0 >= x1 || y0 >= y1 || g_nDirty >= MAX_DIRTY) return;
    int ph = imin((int)((fy - iy) * g_ph) * g_ph + (int)((fx - ix) * g_ph), g_ph * g_ph - 1);
    const uint32_t* src = sp.px + (frame * g_ph * g_ph + ph) * sp.size * sp.size;
    for (int y = y0; y < y1; y++) {
        uint32_t* d = g_px + y * g_bw;
        const uint32_t* s = src + (y - iy) * sp.size - ix;
        for (int x = x0; x < x1; x++) {
            uint32_t c = s[x];
            if (!c) continue;
            if (fade < 256) c = mul(c, fade);
            uint32_t a = c >> 24;
            d[x] = d[x] ? c + mul(d[x], 256 - a - (a >> 7)) : c;
        }
    }
    g_dirty[g_nDirty++] = { (int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1 };
}

static inline int frameOf(float angle) { int f = (int)floorf(angle * g_frames / 6.2831853f) % g_frames; return f < 0 ? f + g_frames : f; }

// ---------- мониторы, снежинки, частицы ----------
struct Flake  { float x, y, vy, phase, sway; uint8_t kind, on; };
struct Drop   { float x, y, k; uint8_t on; };
struct Debris { float x, y, vx, vy, life; uint8_t kind, spin; };
struct Mon {
    HWND wnd; int l, t, r, b;
    float floorY; float* H; int n;     // сугроб внизу
    Flake* f; int nf;
    Drop* d; int nd;
    int full; bool off;                // сколько проверок подряд видим полноэкранную игру; снег скрыт
};
static Mon g_mon[MAX_MON]; static int g_nMon;
static Debris g_deb[MAX_DEBRIS]; static int g_nDeb;
static bool g_rebuild;

static void addDebris(float x, float y, float vx, float vy) {
    int i = g_nDeb < MAX_DEBRIS ? g_nDeb++ : (int)(rnd() % MAX_DEBRIS);
    g_deb[i] = { x, y, vx, vy, 0.9f + frnd() * 1.1f, (uint8_t)(rnd() % g_th->debris), (uint8_t)rnd() };
}

// ---------- окна ----------
struct Ent {
    HWND h; int ox, oy, ox2, oy2;       // поправка GetWindowRect -> видимая рамка
    int l, t, r, b, dx, dy;             // видимая рамка и сдвиг за кадр
    bool platform, task, hidden, full;
    float* H; int n;                    // сугроб (выделяется при первой упавшей снежинке)
    int dir[2], ext[2]; float rev[2][3];// распознавание тряски
    int wet;                            // сколько струек дождя на окне
};
static Ent g_ent[MAX_ENT], g_tmp[MAX_ENT]; static int g_nEnt, g_nTmp;
static uint8_t g_vis[16384 / 2];
static bool g_needRaise; static int g_overlaysSeen, g_nShown;
static float g_time;

static const Mon* monAt(int x, int y) {
    for (int i = 0; i < g_nMon; i++) if (x >= g_mon[i].l && x < g_mon[i].r && y >= g_mon[i].t && y < g_mon[i].b) return &g_mon[i];
    return nullptr;
}

// Предел толщины в столбике: лёгкие волны, у окна — скат к углам.
static float capAt(int i, int n, bool floor) {
    float w = 0.78f + 0.14f * sinf(i * 0.045f) + 0.08f * sinf(i * 0.137f + 1.7f);
    if (floor) return FLOOR_MAX * g_scale * w;
    float d = (float)imin(i, n - 1 - i) * CW - 4;
    return d <= 0 ? 0 : WINDOW_MAX * g_scale * w * fminf(1, sqrtf(d / 26));
}

static bool deposit(float* H, int n, int c, bool floor, float amount) {
    if (c < 0 || c >= n || H[c] >= capAt(c, n, floor)) return false;
    static const float K[9] = { 0.04f, 0.08f, 0.13f, 0.16f, 0.18f, 0.16f, 0.13f, 0.08f, 0.04f };
    for (int k = -4; k <= 4; k++) {
        int i = c + k;
        if (i >= 0 && i < n) { float m = capAt(i, n, floor); if (H[i] < m) H[i] = fminf(m, H[i] + amount * K[k + 4] / CW); }
    }
    return true;
}

// Крутые края осыпаются.
static void relax(float* H, int n, bool floor) {
    const float S = 0.7f;
    for (int i = 0; i + 1 < n; i++) {
        float d = H[i] - H[i + 1];
        if (d > S || d < -S) {
            int to = d > 0 ? i + 1 : i, from = d > 0 ? i : i + 1;
            float m = (fabsf(d) - S) * 0.2f, room = capAt(to, n, floor) - H[to];
            if (room > 0) { m = fminf(m, room); H[to] += m; H[from] -= m; }
        }
    }
}

static bool covers(const Ent& a, const Ent& e) { return !a.hidden && a.t <= e.t && a.b > e.t - 2 && a.l < e.r && a.r > e.l; }

static bool visibleAt(int idx, int x) {
    for (int j = 0; j < idx; j++) if (covers(g_ent[j], g_ent[idx]) && x >= g_ent[j].l && x < g_ent[j].r) return false;
    return true;
}

// Какие столбики сугроба окна не закрыты окнами, лежащими выше.
static void computeVis(int idx) {
    const Ent& e = g_ent[idx];
    memset(g_vis, 1, e.n);
    for (int j = 0; j < idx; j++) if (covers(g_ent[j], e)) {
        int a = imax(0, (g_ent[j].l - e.l) / CW), b = imin(e.n, (g_ent[j].r - e.l + CW - 1) / CW);
        if (b > a) memset(g_vis + a, 0, b - a);
    }
}

// Сбросить весь снег окна частицами.
static void burst(int idx, float power) {
    Ent& e = g_ent[idx];
    if (!e.H) return;
    if (!e.hidden) {
        computeVis(idx);
        float vol = 0;
        for (int i = 0; i < e.n; i++) if (g_vis[i]) vol += e.H[i] * CW;
        float per = fmaxf(9, vol / 600), acc = frnd() * per;
        float wx = clampf(e.dx * 18.0f, -350, 350), wy = clampf(e.dy * 18.0f, -250, 250);
        for (int i = 0; i < e.n; i++) if (g_vis[i])
            for (acc += e.H[i] * CW; acc >= per; acc -= per)
                addDebris(e.l + i * CW + frnd() * CW, e.t - frnd() * e.H[i], wx + srnd() * 260 * power, wy - frnd() * 330 * power);
    }
    free(e.H); e.H = nullptr;
}

static void shedWater(const Ent& e);
static void setRect(Ent& e, const RECT& w) { e.l = w.left + e.ox; e.t = w.top + e.oy; e.r = w.right + e.ox2; e.b = w.bottom + e.oy2; }

static BOOL CALLBACK enumProc(HWND h, LPARAM) {
    if (g_nTmp >= MAX_ENT) return FALSE;
    if (!IsWindowVisible(h) || IsIconic(h)) return TRUE;
    wchar_t cls[40]; cls[0] = 0; GetClassNameW(h, cls, 40);
    if (!lstrcmpW(cls, OVERLAY_CLASS)) { g_overlaysSeen++; return TRUE; }
    if (!lstrcmpW(cls, L"Progman") || !lstrcmpW(cls, L"WorkerW")) return TRUE;
    LONG ex = GetWindowLongW(h, GWL_EXSTYLE), st = GetWindowLongW(h, GWL_STYLE);
    bool task = !lstrcmpW(cls, L"Shell_TrayWnd") || !lstrcmpW(cls, L"Shell_SecondaryTrayWnd");
    if ((ex & WS_EX_TRANSPARENT) && !task) return TRUE;            // чужие «сквозные» оверлеи
    RECT w; if (!GetWindowRect(h, &w) || w.right - w.left < 8 || w.bottom - w.top < 8) return TRUE;
    DWORD cloaked = 0; DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
    if (cloaked) return TRUE;
    if (ex & WS_EX_LAYERED) { BYTE a; DWORD fl; COLORREF ck; if (GetLayeredWindowAttributes(h, &ck, &a, &fl) && (fl & LWA_ALPHA) && a < 16) return TRUE; }
    bool caption = (st & WS_CAPTION) == WS_CAPTION, layered = ex & WS_EX_LAYERED;
    if (layered && (ex & WS_EX_TOPMOST) && !caption && !task) {                             // прозрачные виджеты на весь экран (BongoCat и т. п.)
        const Mon* m = monAt((w.left + w.right) / 2, (w.top + w.bottom) / 2);
        if (m && (w.right - w.left) * 10 >= (m->r - m->l) * 9 && (w.bottom - w.top) * 10 >= (m->b - m->t) * 9) return TRUE;
    }
    Ent e; memset(&e, 0, sizeof e);
    e.h = h; e.task = task;
    RECT v;
    if (!task && DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &v, sizeof v) == S_OK) {
        e.ox = v.left - w.left; e.oy = v.top - w.top; e.ox2 = v.right - w.right; e.oy2 = v.bottom - w.bottom;
    }
    setRect(e, w);
    e.platform = !task && !(ex & WS_EX_NOACTIVATE) && (caption || (!layered && !(ex & WS_EX_TOOLWINDOW) && ((ex & WS_EX_APPWINDOW) || !GetWindow(h, GW_OWNER))))
        && e.r - e.l >= 120 && e.b - e.t >= 60;
    // Полноэкранный режим: нет ни заголовка, ни рамки. Развёрнутое окно (Chrome и т. п.) сюда не попадает.
    e.full = !task && !caption && !(ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) && !((st & WS_MAXIMIZE) && (st & WS_THICKFRAME))
        && lstrcmpW(cls, L"XamlExplorerHostIslandWindow") && lstrcmpW(cls, L"Windows.UI.Core.CoreWindow") && lstrcmpW(cls, L"MultitaskingViewFrame");
    if (g_overlaysSeen < g_nShown) g_needRaise = true;
    g_tmp[g_nTmp++] = e;
    return TRUE;
}

static void scanWindows() {
    g_nTmp = 0; g_overlaysSeen = 0; g_needRaise = false;
    EnumWindows(enumProc, 0);
    // перенести накопленное состояние на новый список
    for (int i = 0; i < g_nEnt; i++) {
        Ent& o = g_ent[i]; int k = 0;
        while (k < g_nTmp && g_tmp[k].h != o.h) k++;
        if (k < g_nTmp) {
            Ent& e = g_tmp[k];
            // координаты берём старые: сдвиг и ресайз обработает updateRects
            e.l = o.l; e.t = o.t; e.r = o.r; e.b = o.b;
            e.H = o.H; e.n = o.n; o.H = nullptr;
            memcpy(e.dir, o.dir, sizeof e.dir); memcpy(e.ext, o.ext, sizeof e.ext); memcpy(e.rev, o.rev, sizeof e.rev);
        } else if (o.H) {
            // окно спрятано на другом виртуальном столе — снег сохраняем, иначе осыпаем
            if (IsWindow(o.h) && IsWindowVisible(o.h) && !IsIconic(o.h) && g_nTmp < MAX_ENT) {
                g_tmp[g_nTmp] = o; g_tmp[g_nTmp++].hidden = true; o.H = nullptr;
            } else burst(i, 0.35f);
        }
    }
    memcpy(g_ent, g_tmp, sizeof(Ent) * g_nTmp); g_nEnt = g_nTmp;
}

// Над полноэкранными играми снег не идёт: окно на этом мониторе прячется совсем, чтобы не мешать игре.
static void checkFullscreen() {
    static int tick; static bool d3d;
    if (tick++ % 5 == 0) { QUERY_USER_NOTIFICATION_STATE q; d3d = SHQueryUserNotificationState(&q) == S_OK && q == QUNS_RUNNING_D3D_FULL_SCREEN; }
    HMONITOR fg = d3d ? MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTONEAREST) : nullptr;
    g_nShown = 0;
    for (int k = 0; k < g_nMon; k++) {
        Mon& m = g_mon[k]; int W = m.r - m.l, H = m.b - m.t; bool full = false;
        for (int i = 0; i < g_nEnt; i++) {                         // решает верхнее окно, занимающее почти весь монитор
            const Ent& e = g_ent[i]; RECT w;
            if (e.task || e.hidden || !GetWindowRect(e.h, &w)) continue;
            if ((imin(w.right, m.r) - imax(w.left, m.l)) * 10 < W * 9 || (imin(w.bottom, m.b) - imax(w.top, m.t)) * 10 < H * 9) continue;
            full = e.full && w.left <= m.l && w.top <= m.t && w.right >= m.r && w.bottom >= m.b;
            break;
        }
        POINT c = { m.l + W / 2, m.t + H / 2 };
        if (d3d && MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST) == fg) full = true;
        m.full = full ? m.full + 1 : 0;
        bool off = m.full >= 4;
        if (off != m.off) { m.off = off; ShowWindow(m.wnd, off ? SW_HIDE : SW_SHOWNOACTIVATE); }
        if (!off) g_nShown++;
    }
}

static void resizePile(Ent& e, int nl, int nr) {
    int nn = imax(1, (nr - nl) / CW);
    if (nn == e.n) return;
    float* H = (float*)calloc(nn, sizeof(float));
    int shift = (nr == e.r && nl != e.l) ? nn - e.n : 0;            // тянут за левый край
    for (int i = 0; i < e.n; i++) { int j = i + shift; if (j >= 0 && j < nn) H[j] = fminf(e.H[i], capAt(j, nn, false)); }
    free(e.H); e.H = H; e.n = nn;
}

static bool trackShake(Ent& e, int axis, int pos) {
    int& dir = e.dir[axis]; int& ext = e.ext[axis];
    const int T = (int)(16 * g_scale);
    if (!dir) { if (!ext) ext = pos; if (pos - ext > T) dir = 1; else if (ext - pos > T) dir = -1; if (dir) ext = pos; return false; }
    if ((pos - ext) * dir > 0) { ext = pos; return false; }
    if ((ext - pos) * dir > T) {
        dir = -dir; ext = pos;
        float* r = e.rev[axis];
        r[0] = r[1]; r[1] = r[2]; r[2] = g_time;
        if (r[0] > 0 && r[2] - r[0] < 0.9f) { r[0] = r[1] = r[2] = 0; return true; }
    }
    return false;
}

static void updateRects() {
    for (int i = 0; i < g_nEnt; i++) {
        Ent& e = g_ent[i];
        if (e.hidden) continue;
        RECT w;
        if (!GetWindowRect(e.h, &w) || IsIconic(e.h)) { burst(i, 0.35f); e.hidden = true; e.platform = false; continue; }
        Ent n = e; setRect(n, w);
        const Mon* m = monAt((n.l + n.r) / 2, n.t + 1);
        bool ok = e.platform && m && n.t > m->t + 6;               // развёрнутым окнам некуда копить
        if (!ok && e.H) burst(i, 0.5f);
        if (e.H) resizePile(e, n.l, n.r);
        e.dx = n.l - e.l; e.dy = n.t - e.t;
        bool sameSize = (n.r - n.l) == (e.r - e.l);
        e.l = n.l; e.t = n.t; e.r = n.r; e.b = n.b;
        if (e.platform && sameSize) {
            bool s = trackShake(e, 0, e.l), s2 = trackShake(e, 1, e.t);
            if (s || s2) { shedWater(e); burst(i, 1); }
        }
    }
    for (int k = 0; k < g_nMon; k++) {
        Mon& m = g_mon[k]; float target = (float)m.b;
        for (int i = 0; i < g_nEnt; i++) {
            const Ent& e = g_ent[i];
            if (e.hidden) continue;
            if (!e.task) { // полноэкранное окно поверх панели задач: панели не видно
                if (e.l <= m.l && e.t <= m.t && e.r >= m.r && e.b >= m.b) break;
                continue;
            }
            if (e.l < m.r && e.r > m.l && e.r - e.l > (m.r - m.l) / 2 && e.t > (m.t + m.b) / 2 && e.t < m.b - 6) { target = (float)e.t; break; }
        }
        m.floorY += (target - m.floorY) * 0.4f;
        if (fabsf(target - m.floorY) < 0.5f) m.floorY = target;
    }
}

// ---------- курсор-метла ----------
static void brushPile(float* H, int n, float left, float base, float x0, float y0, float x1, float y1, float vx, float vy, const uint8_t* vis) {
    float R = BRUSH * g_scale, len = hypotf(x1 - x0, y1 - y0);
    if (len < 0.5f) return;
    if (fmaxf(y0, y1) < base - FLOOR_MAX * g_scale - R || fminf(y0, y1) > base + 3) return;
    int steps = imin(400, 1 + (int)(len / (R * 0.4f)));
    float acc = frnd() * 9;
    for (int s = 1; s <= steps; s++) {
        float sx = x0 + (x1 - x0) * s / steps, sy = y0 + (y1 - y0) * s / steps;
        if (sy > base + 3 || sy < base - FLOOR_MAX * g_scale - R) continue;
        int a = imax(0, (int)((sx - R - left) / CW)), b = imin(n - 1, (int)((sx + R - left) / CW));
        for (int i = a; i <= b; i++) {
            if (H[i] <= 0.05f || (vis && !vis[i])) continue;
            float cx = left + (i + 0.5f) * CW, dx = cx - sx, q = R * R - dx * dx;
            if (q <= 0) continue;
            float keep = fmaxf(0, base - (sy + sqrtf(q)));
            if (keep >= H[i]) continue;
            float cut = H[i] - keep;
            for (acc += cut * CW; acc >= 9; acc -= 9)
                addDebris(cx, base - keep - frnd() * cut, vx * (0.15f + frnd() * 0.35f) + srnd() * 130, vy * 0.2f - 60 - frnd() * 260);
            H[i] = keep;
        }
    }
}

static void brushAll(float dt) {
    static POINT prev; static bool have;
    POINT c; if (!GetCursorPos(&c)) return;
    if (!have) { prev = c; have = true; }
    float vx = clampf((c.x - prev.x) / dt, -1600, 1600), vy = clampf((c.y - prev.y) / dt, -900, 900);
    if (c.x != prev.x || c.y != prev.y) {
        for (int i = 0; i < g_nMon; i++) {
            Mon& m = g_mon[i];
            if (!m.off) brushPile(m.H, m.n, (float)m.l, m.floorY, (float)prev.x, (float)prev.y, (float)c.x, (float)c.y, vx, vy, nullptr);
        }
        for (int i = 0; i < g_nEnt; i++) {
            Ent& e = g_ent[i];
            if (!e.H || e.hidden) continue;
            computeVis(i);
            // движение считаем относительно окна: при перетаскивании за заголовок снег не стирается
            brushPile(e.H, e.n, (float)e.l, (float)e.t, (float)prev.x + e.dx, (float)prev.y + e.dy, (float)c.x, (float)c.y, vx, vy, g_vis);
        }
    }
    prev = c;
}

#include "rain.h"
// ---------- физика ----------
// Куча постепенно исчезает: её смывает дождь или она отключена.
static void melt(float* H, int n, float d) { for (int i = 0; i < n; i++) H[i] = fmaxf(0, H[i] - d); }

static void spawn(Mon& m, Flake& f, bool anywhereAbove) {
    f.kind = g_th->pick[rnd() & 15];
    if (g_th == &THEMES[TH_WINTER] && f.kind == 5 && (rnd() & 1)) f.kind = 6;
    f.x = m.l + frnd() * (m.r - m.l);
    f.y = m.t - 10 - (anywhereAbove ? frnd() * (m.b - m.t) : frnd() * 30);
    f.vy = (48 + imin(f.kind, 5) * 11 + frnd() * 26) * g_scale * g_th->fall;
    f.phase = frnd() * 6.283f; f.sway = (8 + frnd() * 20) * g_th->sway;
    f.on = 1;
}

static void simulate(float dt) {
    float t = g_intensity / 100.0f, t15 = t * sqrtf(t);
    float v = g_speed / 100.0f, speed = 0.4f + 5.2f * v * sqrtf(v);
    float gust = 0.55f + 0.45f * sinf(g_time * 0.7f) * sinf(g_time * 0.23f + 1);
    float wind = 9 * sinf(g_time * 0.19f) + 720 * v * v * v * gust;
    float amount = (5.0f - 3.2f * t);
    static int plat[MAX_ENT]; int np = 0;
    for (int i = 0; i < g_nEnt; i++) {
        Ent& e = g_ent[i];
        if (!e.platform || e.hidden) continue;
        const Mon* m = monAt((e.l + e.r) / 2, e.t + 1);
        if (m && e.t > m->t + 6 && e.r - e.l < 16384) plat[np++] = i;
    }
    for (int k = 0; k < g_nMon; k++) {
        Mon& m = g_mon[k];
        if (m.off) continue;
        int want = g_season ? imin(m.nf, (int)(m.nf * g_th->count * (0.035f + 0.965f * t15))) : 0;
        float W = (float)(m.r - m.l);
        for (int i = 0; i < m.nf; i++) {
            Flake& f = m.f[i];
            if (!f.on) { if (i < want) spawn(m, f, true); else continue; }
            float y0 = f.y;
            f.phase += dt * 1.6f;
            f.y += f.vy * speed * dt;
            f.x += (wind * (0.65f + 0.1f * f.kind) + sinf(f.phase) * f.sway) * dt;
            if (f.x < m.l - 8) f.x += W + 16; else if (f.x > m.r + 8) f.x -= W + 16;
            bool landed = false;
            float area = (g_th->r[f.kind] + 0.6f); area = fminf(area, 3.4f); area = area * area * amount * g_scale * g_scale;
            if (f.y > m.t) for (int p = 0; p < np; p++) {
                Ent& e = g_ent[plat[p]];
                if (f.x < e.l || f.x >= e.r || y0 >= e.t || f.y < e.t - WINDOW_MAX * g_scale) continue;
                int c = (int)(f.x - e.l) / CW;
                float top = e.t - (e.H && c < e.n ? e.H[c] : 0);
                if (y0 >= top || f.y < top) continue;              // пересекли поверхность именно в этом кадре
                if (rnd() % 100 >= 40) continue;                   // часть пролетает «перед» окном — к нижним окнам и низу экрана
                if (!visibleAt(plat[p], (int)f.x)) continue;
                if (!e.H) { e.n = imax(1, (e.r - e.l) / CW); e.H = (float*)calloc(e.n, sizeof(float)); }
                if (deposit(e.H, e.n, c, false, area)) { landed = true; break; }   // если предел набран — летит дальше
            }
            int c = (int)(f.x - m.l) / CW;
            if (!landed && f.y >= m.floorY - (f.x >= m.l && c < m.n ? m.H[c] : 0)) {
                if (f.x >= m.l && g_pile) deposit(m.H, m.n, c, true, area);
                landed = true;
            }
            if (landed) { if (i < want) spawn(m, f, false); else f.on = 0; }
        }
        relax(m.H, m.n, true);
        if (!g_pile) melt(m.H, m.n, 30 * g_scale * dt); else if (!g_season) melt(m.H, m.n, 5 * g_scale * dt);
    }
    for (int i = 0; i < g_nEnt; i++) if (g_ent[i].H) {
        relax(g_ent[i].H, g_ent[i].n, false);
        if (!g_season) melt(g_ent[i].H, g_ent[i].n, 5 * g_scale * dt);
    }
    simulateRain(dt, wind, plat, np);

    float drag = expf(-1.6f * dt);
    for (int i = 0; i < g_nDeb;) {
        Debris& d = g_deb[i];
        d.life -= dt; d.vy += 720 * g_scale * dt;
        d.vx = (d.vx - wind * 0.4f) * drag + wind * 0.4f; d.vy *= drag;
        d.x += d.vx * dt; d.y += d.vy * dt;
        if (d.life <= 0) { d = g_deb[--g_nDeb]; continue; }
        i++;
    }
}

// ---------- отрисовка ----------
static uint32_t g_ramp[64];
static void buildRamp() {
    for (int i = 0; i < 64; i++) {
        float k = fminf(1, i / (22.0f * g_scale));
        int a = 248, R = (int)((255 - 50 * k) * a / 255), G = (int)((255 - 30 * k) * a / 255), B = (int)((255 - 6 * k) * a / 255);
        g_ramp[i] = (uint32_t)a << 24 | R << 16 | G << 8 | B;
    }
}

static void drawPile(const float* H, int n, int left, int base, const uint8_t* vis, float maxH, int W, int Hh) {
    int x0 = imax(0, left), x1 = imin(W, left + n * CW);
    int top = imax(0, base - (int)maxH - 3), bot = imin(Hh, base);
    if (x0 >= x1 || top >= bot || g_nDirty >= MAX_DIRTY) return;
    for (int x = x0; x < x1; x++) {
        int c = (x - left) / CW;
        if (vis && !vis[c]) continue;
        float h = H[c];
        if ((x - left) & 1) h = (h + H[imin(c + 1, n - 1)]) * 0.5f;
        if (h < 0.35f) continue;
        float ys = base - h; int yi = (int)floorf(ys);
        float cov = 1 - (ys - yi);
        if (g_tex) {                                               // куча лепестков или листьев
            const uint32_t* t = g_tex + ((x - left) & (TEX_W - 1));
            for (int y = imax(yi, 0); y < bot; y++) { uint32_t q = t[((base - y) & (TEX_H - 1)) * TEX_W]; g_px[y * g_bw + x] = y == yi ? mul(q, (uint32_t)(cov * 256)) : q; }
            continue;
        }
        if (yi - 1 >= 0 && yi - 1 < bot) g_px[(yi - 1) * g_bw + x] = mul(0x50233043, (uint32_t)(cov * 256));  // мягкий контур
        if (yi >= 0 && yi < bot) { uint32_t o = mul(0x50233043, (uint32_t)((1 - cov) * 256)); g_px[yi * g_bw + x] = o + mul(g_ramp[0], (uint32_t)(cov * 255)); }
        uint32_t* p = g_px + imax(yi + 1, 0) * g_bw + x;
        for (int y = imax(yi + 1, 0); y < bot; y++, p += g_bw) {
            uint32_t q = (uint32_t)(x * 374761393u + (base - y) * 668265263u); q = (q ^ q >> 13) * 1274126177u; // зернистость
            *p = g_ramp[imin(63, y - yi + (int)(q >> 30))];
        }
    }
    g_dirty[g_nDirty++] = { (int16_t)x0, (int16_t)top, (int16_t)x1, (int16_t)bot };
    if (g_tex) for (int i = 3, step = imax(4, (int)(6 * g_scale)); i < n * CW; i += step) {      // целые листья на поверхности
        int c = i / CW;
        if ((vis && !vis[c]) || H[c] < 2.5f) continue;
        uint32_t q = (uint32_t)i * 2654435761u; q ^= q >> 15;
        drawSprite(g_th->pick[q & 15], (float)(left + i), base - H[c] + 1 + (q >> 8 & 3), (q >> 4 & 255) % g_frames, 256, W, bot);
    }
}

static bool render() {
    bool ok = true;
    for (int k = 0; k < g_nMon; k++) {
        Mon& m = g_mon[k]; int W = m.r - m.l, H = m.b - m.t;
        if (m.off) continue;
        g_nDirty = 0;
        for (int i = g_nEnt - 1; i >= 0; i--) {
            Ent& e = g_ent[i];
            if (!e.H || e.hidden || e.r <= m.l || e.l >= m.r || e.t <= m.t || e.t > m.b + 20) continue;
            computeVis(i);
            drawPile(e.H, e.n, e.l - m.l, e.t - m.t, g_vis, WINDOW_MAX * g_scale, W, H);
        }
        drawPile(m.H, m.n, 0, (int)m.floorY - m.t, nullptr, FLOOR_MAX * g_scale, W, H);
        uint32_t vis = (uint32_t)(100 - g_transp) * 256 / 100;
        if (vis) for (int i = 0; i < m.nf; i++) { const Flake& f = m.f[i]; if (f.on && f.y > m.t - 14) drawSprite(f.kind, f.x - m.l, f.y - m.t, frameOf(f.phase * (0.5f + 0.22f * (i & 3)) * (i & 4 ? 1 : -1)), vis, W, H); }
        for (int i = 0; i < g_nDeb; i++) {
            const Debris& d = g_deb[i];
            if (d.y < m.floorY) drawSprite(d.kind, d.x - m.l, d.y - m.t, frameOf(d.spin * 0.1f + d.life * (d.spin & 1 ? 9 : -7)), (uint32_t)(clampf(d.life * 2, 0, 1) * 256), W, H);
        }
        drawRain(m, vis / 256.0f, W, H);
        POINT dst = { m.l, m.t }, src = { 0, 0 }; SIZE sz = { W, H };
        BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        if (!UpdateLayeredWindow(m.wnd, nullptr, &dst, &sz, g_dc, &src, 0, &bf, ULW_ALPHA)) ok = false;
        // стираем только нарисованное, а не весь экран
        for (int i = 0; i < g_nDirty; i++) {
            const Dirty& d = g_dirty[i];
            for (int y = d.y0; y < d.y1; y++) memset(g_px + y * g_bw + d.x0, 0, (d.x1 - d.x0) * 4);
        }
    }
    return ok;
}

// ---------- мониторы ----------
static LRESULT CALLBACK overlayProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DISPLAYCHANGE) g_rebuild = true;
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(h, m, w, l);
}

static void freeMonitors() {
    for (int i = 0; i < g_nMon; i++) { DestroyWindow(g_mon[i].wnd); free(g_mon[i].H); free(g_mon[i].f); free(g_mon[i].d); }
    g_nMon = 0;
    if (g_dc) { DeleteDC(g_dc); g_dc = nullptr; }
    if (g_bmp) { DeleteObject(g_bmp); g_bmp = nullptr; }
}

static BOOL CALLBACK monProc(HMONITOR, HDC, LPRECT r, LPARAM) {
    if (g_nMon >= MAX_MON) return FALSE;
    Mon& m = g_mon[g_nMon++]; memset(&m, 0, sizeof m);
    m.l = r->left; m.t = r->top; m.r = r->right; m.b = r->bottom;
    return TRUE;
}

static bool buildMonitors() {
    freeMonitors();
    EnumDisplayMonitors(nullptr, nullptr, monProc, 0);
    g_bw = g_bh = 0;
    for (int i = 0; i < g_nMon; i++) {
        Mon& m = g_mon[i]; int W = m.r - m.l, H = m.b - m.t;
        g_bw = imax(g_bw, W); g_bh = imax(g_bh, H);
        m.floorY = (float)m.b; m.n = (W + CW - 1) / CW; m.H = (float*)calloc(m.n, sizeof(float));
        m.nf = (int)(MAX_FLAKES * clampf(W * (float)H / (1920.0f * 1080 * g_scale * g_scale), 0.3f, 4));
        m.f = (Flake*)calloc(m.nf, sizeof(Flake));
        m.nd = m.nf * MAX_DROPS / MAX_FLAKES; m.d = (Drop*)calloc(m.nd, sizeof(Drop));
        m.wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            OVERLAY_CLASS, L"", WS_POPUP, m.l, m.t, W, H, nullptr, nullptr, g_inst, nullptr);
        SetPropW(m.wnd, L"NonRudeHWND", (HANDLE)1);                // не считать нас полноэкранным приложением
        ShowWindow(m.wnd, SW_SHOWNOACTIVATE);
    }
    if (!g_nMon) return false;
    BITMAPINFO bi; memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = g_bw; bi.bmiHeader.biHeight = -g_bh;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    g_dc = CreateCompatibleDC(nullptr);
    g_bmp = CreateDIBSection(g_dc, &bi, DIB_RGB_COLORS, (void**)&g_px, nullptr, 0);
    if (!g_bmp) return false;
    SelectObject(g_dc, g_bmp);
    return true;
}

static DWORD WINAPI worker(void*) {
    WNDCLASSW wc; memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = overlayProc; wc.hInstance = g_inst; wc.lpszClassName = OVERLAY_CLASS;
    RegisterClassW(&wc);
    LONG theme = g_theme, nocap = 0;
    buildTheme(theme); buildRamp();
    g_dirty = (Dirty*)malloc(sizeof(Dirty) * MAX_DIRTY);
    g_rebuild = true;
    LARGE_INTEGER fq, now, last; QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&last);
    float lastScan = -1, lastRaise = -1;
    int warm = 0;
    while (!g_quit) {
        MSG msg; while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        if (g_paused) {
            for (int i = 0; i < g_nMon; i++) ShowWindow(g_mon[i].wnd, SW_HIDE);
            while (g_paused && !g_quit) {                          // на паузе процессор не тратится совсем
                MsgWaitForMultipleObjects(1, &g_wake, FALSE, INFINITE, QS_ALLINPUT);
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
            }
            for (int i = 0; i < g_nMon; i++) if (!g_mon[i].off) ShowWindow(g_mon[i].wnd, SW_SHOWNOACTIVATE);
            QueryPerformanceCounter(&last); lastRaise = -1;
            continue;
        }
        if (g_rebuild) { g_rebuild = false; if (!buildMonitors()) { Sleep(500); g_rebuild = true; continue; } nocap = 0; g_nShown = g_nMon; }
        if (theme != g_theme) { theme = g_theme; buildTheme(theme); }
        if (nocap != g_nocap) {
            nocap = g_nocap;
            for (int i = 0; i < g_nMon; i++) SetWindowDisplayAffinity(g_mon[i].wnd, nocap ? 0x11 /* WDA_EXCLUDEFROMCAPTURE */ : 0);
        }

        // не чаще ~60 (в экономном режиме ~30) кадров в секунду, в такт с композитором
        float dt;
        for (;;) {
            QueryPerformanceCounter(&now); dt = (float)((now.QuadPart - last.QuadPart) / (double)fq.QuadPart);
            if (dt >= (g_eco ? 0.029f : 0.0125f)) break;
            LARGE_INTEGER a = now, b;
            if (DwmFlush() != S_OK) Sleep(15);
            QueryPerformanceCounter(&b);
            if ((b.QuadPart - a.QuadPart) * 2000 < fq.QuadPart) Sleep(1);  // экран погашен: не крутить цикл вхолостую
        }
        last = now; dt = fminf(dt, 0.05f); g_time += dt;

        if (g_time - lastScan > 0.1f) {
            lastScan = g_time; scanWindows(); checkFullscreen();
            if (g_needRaise && g_time - lastRaise > 0.5f) {
                lastRaise = g_time;
                for (int i = 0; i < g_nMon; i++) SetWindowPos(g_mon[i].wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            }
        }
        if (!g_nShown) { Sleep(150); lastScan = -1; continue; }    // игра на всех экранах: только ждём её закрытия
        updateRects();
        if (InterlockedExchange(&g_dropAll, 0)) {
            for (int i = 0; i < g_nEnt; i++) { shedWater(g_ent[i]); burst(i, 0.8f); }
            for (int k = 0; k < g_nMon; k++) for (int i = 0; i < g_mon[k].n; i++) {
                Mon& m = g_mon[k];
                if (frnd() * 60 < m.H[i]) addDebris((float)m.l + i * CW, m.floorY - m.H[i], srnd() * 220, -120 - frnd() * 300);
                m.H[i] = 0;
            }
        }
        brushAll(dt);
        simulate(dt);
        if (!render()) Sleep(100);                                 // например, экран блокировки
        if (++warm == 120) SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1); // отдать память, нужную только при старте
    }
    freeMonitors();
    return 0;
}

// ---------- интерфейс ----------
enum { ID_PAUSE = 100, ID_DROP, ID_EXIT, ID_SETTINGS, WM_TRAY = WM_APP + 1, WM_SHOWUI, WM_UPDATE };
static HWND g_main, g_ui; static wchar_t g_exe[MAX_PATH], g_ini[MAX_PATH]; static UINT g_taskbarMsg;

struct Slider { volatile LONG* value; const wchar_t *key, *title; };
static const Slider SLIDERS[] = {
    { &g_intensity, L"intensity",    L"Количество снега" },
    { &g_speed,     L"speed",        L"Скорость и ветер" },
    { &g_transp,    L"transparency", L"Прозрачность в полёте" },
};
static void save() {
    wchar_t b[16];
    for (const Slider& s : SLIDERS) { wsprintfW(b, L"%d", (int)*s.value); WritePrivateProfileStringW(L"snow", s.key, b, g_ini); }
    WritePrivateProfileStringW(L"snow", L"eco", g_eco ? L"1" : L"0", g_ini);
    WritePrivateProfileStringW(L"snow", L"hide_from_screenshots", g_nocap ? L"1" : L"0", g_ini);
    WritePrivateProfileStringW(L"snow", L"auto_update", g_autoupd ? L"1" : L"0", g_ini);
    WritePrivateProfileStringW(L"snow", L"rain", g_rain ? L"1" : L"0", g_ini);
    WritePrivateProfileStringW(L"snow", L"season", g_season ? L"1" : L"0", g_ini);
    WritePrivateProfileStringW(L"snow", L"pile_on_taskbar", g_pile ? L"1" : L"0", g_ini);
    wsprintfW(b, L"%d", (int)g_theme); WritePrivateProfileStringW(L"snow", L"theme", b, g_ini);
}

// ---------- автозапуск ----------
// Программы с правами администратора Windows не запускает из обычной автозагрузки,
// поэтому используется задача Планировщика: она стартует при входе в систему без запроса UAC.
static bool autostartOn() {
    wchar_t p[MAX_PATH]; UINT n = GetSystemDirectoryW(p, MAX_PATH - 64);
    lstrcpyW(p + n, L"\\Tasks\\"); lstrcatW(p, TASK_NAME);
    if (GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES) return true;
    return GetLastError() == ERROR_ACCESS_DENIED;
}

static void xmlCat(wchar_t* out, const wchar_t* in) {
    for (out += lstrlenW(out); *in; in++) {
        const wchar_t* r = *in == L'&' ? L"&amp;" : *in == L'<' ? L"&lt;" : *in == L'>' ? L"&gt;" : nullptr;
        if (r) { lstrcpyW(out, r); out += lstrlenW(r); } else *out++ = *in;
    }
    *out = 0;
}

// Выполняется в отдельном процессе с правами администратора.
static int registerTask(bool on, const wchar_t* user) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ITaskService* svc = nullptr; ITaskFolder* dir = nullptr;
    VARIANT none; VariantInit(&none);
    HRESULT hr = CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_ITaskService, (void**)&svc);
    if (SUCCEEDED(hr)) hr = svc->Connect(none, none, none, none);
    BSTR root = SysAllocString(L"\\"), name = SysAllocString(TASK_NAME);
    if (SUCCEEDED(hr)) hr = svc->GetFolder(root, &dir);
    if (SUCCEEDED(hr) && !on) hr = dir->DeleteTask(name, 0);
    if (SUCCEEDED(hr) && on) {
        static wchar_t x[8192];
        lstrcpyW(x, L"<?xml version=\"1.0\" encoding=\"UTF-16\"?><Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">"
            L"<Triggers><LogonTrigger><Enabled>true</Enabled><UserId>");
        xmlCat(x, user);
        lstrcatW(x, L"</UserId></LogonTrigger></Triggers><Principals><Principal id=\"A\"><UserId>");
        xmlCat(x, user);
        lstrcatW(x, L"</UserId><LogonType>InteractiveToken</LogonType><RunLevel>HighestAvailable</RunLevel></Principal></Principals>"
            L"<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
            L"<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Priority>5</Priority></Settings>"
            L"<Actions Context=\"A\"><Exec><Command>\"");
        xmlCat(x, g_exe);
        lstrcatW(x, L"\"</Command><Arguments>--tray</Arguments></Exec></Actions></Task>");
        BSTR xml = SysAllocString(x); IRegisteredTask* t = nullptr;
        hr = dir->RegisterTask(name, xml, TASK_CREATE_OR_UPDATE, none, none, TASK_LOGON_INTERACTIVE_TOKEN, none, &t);
        SysFreeString(xml); if (t) t->Release();
    }
    if (dir) dir->Release();
    if (svc) svc->Release();
    return FAILED(hr);
}

static void setAutostart(bool on) {
    wchar_t args[600], user[260], dom[260];
    lstrcpyW(args, L"--autostart-off");
    if (on) {
        if (!GetEnvironmentVariableW(L"USERNAME", user, 260) || !GetEnvironmentVariableW(L"USERDOMAIN", dom, 260)) return;
        lstrcpyW(args, L"--autostart-on \""); lstrcatW(args, dom); lstrcatW(args, L"\\"); lstrcatW(args, user); lstrcatW(args, L"\"");
    }
    SHELLEXECUTEINFOW si; memset(&si, 0, sizeof si);
    si.cbSize = sizeof si; si.fMask = SEE_MASK_NOCLOSEPROCESS; si.hwnd = g_ui; si.lpVerb = L"runas"; si.lpFile = g_exe; si.lpParameters = args;
    DWORD code = 1, err = 0;
    if (!ShellExecuteExW(&si)) err = GetLastError();
    else if (si.hProcess) { WaitForSingleObject(si.hProcess, 20000); GetExitCodeProcess(si.hProcess, &code); CloseHandle(si.hProcess); }
    if (!code) WritePrivateProfileStringW(L"snow", L"task", on ? L"2" : nullptr, g_ini);
    if (code && err != ERROR_CANCELLED) MessageBoxW(g_ui, L"Не удалось изменить автозапуск.", L"Снег на рабочем столе", MB_ICONWARNING);
}
static void trayIcon(DWORD op) {
    NOTIFYICONDATAW n; memset(&n, 0, sizeof n);
    n.cbSize = sizeof n; n.hWnd = g_main; n.uID = 1; n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP; n.uCallbackMessage = WM_TRAY;
    n.hIcon = (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    lstrcpyW(n.szTip, L"Снег на рабочем столе");
    Shell_NotifyIconW(op, &n);
}

static void togglePause() {
    InterlockedXor(&g_paused, 1); SetEvent(g_wake);
    if (g_ui) InvalidateRect(g_ui, nullptr, FALSE);
}

#include "update.h"
#include "ui.h"

static bool elevated() {
    HANDLE t; TOKEN_ELEVATION e = {}; DWORD n;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) return false;
    GetTokenInformation(t, TokenElevation, &e, sizeof e, &n); CloseHandle(t);
    return e.TokenIsElevated;
}

static LRESULT CALLBACK mainProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == g_taskbarMsg && m) { trayIcon(NIM_ADD); return 0; }   // Проводник перезапустился
    switch (m) {
    case WM_SHOWUI: showUi(); return 0;
    case WM_UPDATE: case WM_TIMER:                                 // новая версия скачана; не мешаем, пока открыты настройки
        if (g_ui) SetTimer(h, 2, 30000, nullptr);
        else { KillTimer(h, 2); if (applyUpdate()) ExitProcess(0); }
        return 0;
    case WM_TRAY:
        if (l == WM_LBUTTONUP) showUi();
        else if (l == WM_RBUTTONUP) {
            HMENU mn = CreatePopupMenu(); POINT p; GetCursorPos(&p);
            AppendMenuW(mn, MF_STRING, ID_SETTINGS, L"Настройки");
            AppendMenuW(mn, MF_STRING, ID_PAUSE, g_paused ? L"Продолжить" : L"Пауза");
            AppendMenuW(mn, MF_STRING, ID_DROP, L"Стряхнуть всё");
            AppendMenuW(mn, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(mn, MF_STRING, ID_EXIT, L"Выход");
            SetMenuDefaultItem(mn, ID_SETTINGS, FALSE);
            SetForegroundWindow(h);
            TrackPopupMenu(mn, TPM_RIGHTBUTTON, p.x, p.y, 0, h, nullptr);
            DestroyMenu(mn);
        }
        return 0;
    case WM_COMMAND:
        if (LOWORD(w) == ID_SETTINGS) showUi();
        else if (LOWORD(w) == ID_PAUSE) togglePause();
        else if (LOWORD(w) == ID_DROP) InterlockedExchange(&g_dropAll, 1);
        else if (LOWORD(w) == ID_EXIT) DestroyWindow(h);
        return 0;
    case WM_ENDSESSION: if (w) save(); return 0;
    case WM_DESTROY: if (g_ui) DestroyWindow(g_ui); trayIcon(NIM_DELETE); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int) {
    GetModuleFileNameW(nullptr, g_exe, MAX_PATH);
    siblingPath(g_ini, L".ini");
    int argc = 0; wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc > 2 && !lstrcmpW(argv[1], L"--autostart-on") && lstrlenW(argv[2]) < 520) return registerTask(true, argv[2]);
    if (argv && argc > 1 && !lstrcmpW(argv[1], L"--autostart-off")) return registerTask(false, nullptr);
    if (argv && argc > 1 && !lstrcmpW(argv[1], L"--check-update")) return HAS_REPO ? checkUpdate() : UPD_NONE;
    bool tray = argv && argc > 1 && !lstrcmpW(argv[1], L"--tray");  // так запускает автозапуск: сразу в трей, без окна
    LocalFree(argv);

    // ACCESS_DENIED: уже работает копия с правами администратора
    g_mutex = CreateMutexW(nullptr, TRUE, L"Local\\" APP L"Singleton");
    if (!g_mutex || GetLastError() == ERROR_ALREADY_EXISTS) {                  // повторный запуск открывает настройки
        HWND o = FindWindowW(MAIN_CLASS, nullptr);
        if (o) { DWORD pid; GetWindowThreadProcessId(o, &pid); AllowSetForegroundWindow(pid); PostMessageW(o, WM_SHOWUI, 0, 0); }
        return 0;
    }
    g_inst = inst; g_rng ^= GetTickCount() | 1; if (!g_rng) g_rng = 1;
    g_scale = GetDpiForSystem() / 96.0f;
    for (const Slider& s : SLIDERS) *s.value = imin(imax((int)GetPrivateProfileIntW(L"snow", s.key, *s.value, g_ini), 0), 100);
    g_eco = GetPrivateProfileIntW(L"snow", L"eco", 0, g_ini) != 0;
    g_autoupd = GetPrivateProfileIntW(L"snow", L"auto_update", 1, g_ini) != 0;
    g_nocap = GetPrivateProfileIntW(L"snow", L"hide_from_screenshots", 0, g_ini) != 0;
    g_theme = imin(imax((int)GetPrivateProfileIntW(L"snow", L"theme", 0, g_ini), 0), TH_N - 1);
    g_rain = GetPrivateProfileIntW(L"snow", L"rain", 0, g_ini) != 0;
    g_season = !g_rain || GetPrivateProfileIntW(L"snow", L"season", 1, g_ini) != 0;
    g_pile = GetPrivateProfileIntW(L"snow", L"pile_on_taskbar", 1, g_ini) != 0;

    WNDCLASSW wc; memset(&wc, 0, sizeof wc);
    wc.hInstance = inst; wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.lpfnWndProc = mainProc; wc.lpszClassName = MAIN_CLASS; RegisterClassW(&wc);
    wc.lpfnWndProc = uiProc; wc.lpszClassName = UI_CLASS; RegisterClassW(&wc);
    g_main = CreateWindowExW(WS_EX_TOOLWINDOW, MAIN_CLASS, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    g_taskbarMsg = RegisterWindowMessageW(L"TaskbarCreated");
    // копии с правами администратора разрешаем принимать эти сообщения от обычных программ и Проводника
    for (UINT m : { (UINT)WM_SHOWUI, (UINT)WM_TRAY, g_taskbarMsg }) ChangeWindowMessageFilterEx(g_main, m, MSGFLT_ALLOW, nullptr);
    trayIcon(NIM_ADD);
    g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_worker = CreateThread(nullptr, 0, worker, nullptr, 0, nullptr);
    if (HAS_REPO) {
        g_updWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        CloseHandle(CreateThread(nullptr, 0, updater, nullptr, 0, nullptr));
    }
    // задача автозапуска от прежней версии ещё без --tray: обновить её, если для этого не нужен запрос UAC
    if (elevated() && autostartOn() && GetPrivateProfileIntW(L"snow", L"task", 0, g_ini) < 2) setAutostart(true);
    if (!tray) showUi();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg); DispatchMessageW(&msg);
    }
    save();
    g_quit = 1; SetEvent(g_wake); WaitForSingleObject(g_worker, 2000);
    return 0;
}
