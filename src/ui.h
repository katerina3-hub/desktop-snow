// Окно настроек: полностью своя отрисовка через GDI+ (библиотека загружается только пока окно открыто).
// Все координаты — в логических единицах, на экран переводятся умножением на g_ui1.
using namespace Gdiplus;

enum El { E_S0, E_S1, E_S2, E_T0, E_T3 = E_T0 + 3, E_RAIN, E_PILE, E_AUTO, E_ECO, E_CAP, E_UPD, E_PAUSE, E_DROP, E_EXIT, E_MIN, E_CLOSE, E_N };
static const int UI_W = 420, UI_H = 780, TOG = 5;
static float g_ui1 = 1;              // масштаб окна настроек: как у системы, но чтобы окно помещалось на экран
static const RectF EL[E_N] = {
    { 20, 258, 380, 74 }, { 20, 338, 380, 74 }, { 20, 418, 380, 74 },
    { 20, 156, 68, 74 }, { 94, 156, 68, 74 }, { 168, 156, 68, 74 }, { 242, 156, 68, 74 }, { 332, 156, 68, 74 },
    { 20, 500, 380, 42 }, { 20, 542, 380, 42 }, { 20, 584, 380, 42 }, { 20, 626, 380, 42 }, { 20, 668, 380, 42 },
    { 20, 724, 120, 40 }, { 150, 724, 120, 40 }, { 280, 724, 120, 40 },
    { 350, 12, 26, 26 }, { 382, 12, 26, 26 },
};
static const float TRACK_L = 40, TRACK_R = 380;

static int   g_hot = -1, g_down = -1, g_focus = E_S0;
static bool  g_kbd, g_autoOn;
static float g_hov[E_N], g_tog[TOG];           // плавность подсветки и переключателей
static ULONG_PTR g_gdip;

static bool isOn(int e) { if (e == E_PILE) return g_pile; if (e == E_UPD) return HAS_REPO && g_autoupd;
    return e == E_AUTO ? g_autoOn : (e == E_ECO ? g_eco : g_nocap) != 0; }
static void repaint() { if (g_ui) InvalidateRect(g_ui, nullptr, FALSE); }
static void wake() { if (g_ui) SetTimer(g_ui, 1, 15, nullptr); repaint(); }

static int hit(LPARAM l) {
    float x = (short)LOWORD(l) / g_ui1, y = (short)HIWORD(l) / g_ui1;
    for (int i = 0; i < E_N; i++) {
        RectF r = EL[i];
        if (i <= E_S2) { r.Y += 34; r.Height -= 34; }   // у ползунка активна только полоса, за остальное окно можно тащить
        if (r.Contains(x, y)) return i;
    }
    return -1;
}

static void setSlider(int i, int v) { InterlockedExchange(SLIDERS[i].value, imax(0, imin(100, v))); repaint(); }
static void slideTo(int i, LPARAM l) { setSlider(i, (int)floorf(((short)LOWORD(l) / g_ui1 - TRACK_L) / (TRACK_R - TRACK_L) * 100 + 0.5f)); }

static void activate(int e) {
    if (e >= E_T0 && e <= E_T3) {                                    // сезон всегда один; повторное нажатие оставляет только дождь
        bool same = g_season && g_theme == e - E_T0;
        InterlockedExchange(&g_theme, e - E_T0); InterlockedExchange(&g_season, !(same && g_rain)); save();
    }
    switch (e) {
    case E_RAIN: InterlockedXor(&g_rain, 1); if (!g_rain) InterlockedExchange(&g_season, 1); save(); break;
    case E_PILE: InterlockedXor(&g_pile, 1); save(); break;
    case E_AUTO: setAutostart(!g_autoOn); g_autoOn = autostartOn(); save(); break;   // показываем то, что получилось на деле
    case E_ECO: InterlockedXor(&g_eco, 1); save(); break;
    case E_CAP: InterlockedXor(&g_nocap, 1); save(); break;
    case E_UPD: if (HAS_REPO) { InterlockedXor(&g_autoupd, 1); save(); if (g_autoupd) SetEvent(g_updWake); } break;
    case E_PAUSE: togglePause(); break;
    case E_DROP: InterlockedExchange(&g_dropAll, 1); break;
    case E_EXIT: DestroyWindow(g_main); return;
    case E_MIN: ShowWindow(g_ui, SW_MINIMIZE); break;
    case E_CLOSE: DestroyWindow(g_ui); return;
    }
    wake();
}

// ---------- рисование ----------
static void rounded(GraphicsPath& p, RectF r, float d) {
    d *= 2; p.Reset();
    p.AddArc(r.X, r.Y, d, d, 180, 90); p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90); p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    p.CloseFigure();
}
static void card(Graphics& g, RectF r, float rad, Color fill, Color line) {
    GraphicsPath p; rounded(p, r, rad);
    SolidBrush b(fill); g.FillPath(&b, &p);
    Pen pn(line, 1); g.DrawPath(&pn, &p);
}
static void text(Graphics& g, const wchar_t* s, const wchar_t* face, float px, float x, float y, float w, Color c, StringAlignment al = StringAlignmentNear) {
    FontFamily ff(face); Font f(&ff, px, FontStyleRegular, UnitPixel);
    FontFamily fb(L"Segoe UI"); Font f2(&fb, px, FontStyleRegular, UnitPixel);
    StringFormat sf(StringFormatFlagsNoWrap); sf.SetAlignment(al);
    SolidBrush b(c);
    g.DrawString(s, -1, f.IsAvailable() ? &f : &f2, RectF(x, y, w, px * 1.7f), &sf, &b);
}
static void flake(Graphics& g, float cx, float cy, float r, Color c, float w) {
    Pen p(c, w); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound);
    for (int a = 0; a < 6; a++) {
        float an = a * 1.0471976f + 0.5235988f, x = cosf(an), y = sinf(an);
        g.DrawLine(&p, cx, cy, cx + x * r, cy + y * r);
        for (int b = -1; b <= 1; b += 2) {
            float a2 = an + b * 0.9f, m = r * 0.55f, l = r * 0.36f;
            g.DrawLine(&p, cx + x * m, cy + y * m, cx + x * m + cosf(a2) * l, cy + y * m + sinf(a2) * l);
        }
    }
}
static void glow(Graphics& g, float cx, float cy, float r, Color in) {
    GraphicsPath p; p.AddEllipse(cx - r, cy - r, 2 * r, 2 * r);
    PathGradientBrush b(&p); b.SetCenterColor(in);
    Color out(0, in.GetR(), in.GetG(), in.GetB()); int n = 1; b.SetSurroundColors(&out, &n);
    g.FillPath(&b, &p);
}
static void pine(Graphics& g, float x, float base, float h, Color body, Color snow) {
    SolidBrush b(body), s(snow);
    for (int i = 0; i < 3; i++) {
        float top = base - h + i * h * 0.25f, bot = top + h * 0.46f, w = h * (0.15f + i * 0.075f);
        PointF t[3] = { { x, top }, { x - w, bot }, { x + w, bot } }; g.FillPolygon(&b, t, 3);
        PointF c[4] = { { x, top }, { x - w * 0.5f, top + h * 0.23f }, { x - w * 0.05f, top + h * 0.17f }, { x + w * 0.32f, top + h * 0.15f } };
        g.FillPolygon(&s, c, 4);
    }
}

static void crown(Graphics& g, float x, float base, float h, Color dark, Color light) {        // лиственное дерево
    SolidBrush t(Color(255, 70, 44, 48)), d(dark), l(light);
    g.FillRectangle(&t, x - h * 0.045f, base - h * 0.45f, h * 0.09f, h * 0.45f);
    g.FillEllipse(&d, x - h * 0.36f, base - h * 0.78f, h * 0.44f, h * 0.42f); g.FillEllipse(&d, x - h * 0.06f, base - h * 0.80f, h * 0.44f, h * 0.44f);
    g.FillEllipse(&d, x - h * 0.24f, base - h, h * 0.48f, h * 0.5f);
    g.FillEllipse(&l, x - h * 0.17f, base - h * 0.95f, h * 0.27f, h * 0.24f); g.FillEllipse(&l, x - h * 0.31f, base - h * 0.72f, h * 0.2f, h * 0.17f);
}

// Значок времени года.
static void glyph(Graphics& g, int th, float x, float y, float r, Color c) {
    if (th == TH_WINTER) { flake(g, x, y, r, c, r * 0.2f); return; }
    SolidBrush b(c); GraphicsState st = g.Save(); g.TranslateTransform(x, y);
    if (th == TH_N) {                                                // капля
        GraphicsPath p; p.AddBezier(0.0f, -r, r * 0.15f, -r * 0.5f, r * 0.72f, -r * 0.1f, r * 0.72f, r * 0.35f);
        p.AddBezier(r * 0.72f, r * 0.35f, r * 0.72f, r * 1.22f, -r * 0.72f, r * 1.22f, -r * 0.72f, r * 0.35f);
        p.AddBezier(-r * 0.72f, r * 0.35f, -r * 0.72f, -r * 0.1f, -r * 0.15f, -r * 0.5f, 0.0f, -r); p.CloseFigure();
        g.FillPath(&b, &p);
        Pen s(Color(120, 255, 255, 255), r * 0.16f); s.SetStartCap(LineCapRound); s.SetEndCap(LineCapRound); g.DrawArc(&s, -r * 0.42f, -r * 0.05f, r * 0.84f, r * 0.84f, 100, 70);
    } else if (th == TH_AUTUMN) {
        g.RotateTransform(-45);
        GraphicsPath p; p.AddBezier(-r * 0.8f, 0.0f, -r * 0.3f, -r * 0.95f, r * 0.6f, -r * 0.6f, r * 1.1f, 0.0f); p.AddBezier(r * 1.1f, 0.0f, r * 0.6f, r * 0.6f, -r * 0.3f, r * 0.95f, -r * 0.8f, 0.0f);
        g.FillPath(&b, &p);
        Pen s(c, r * 0.17f); g.DrawLine(&s, -r * 1.25f, 0.0f, -r * 0.7f, 0.0f);
        Pen v(Color(110, 60, 20, 20), r * 0.12f); g.DrawLine(&v, -r * 0.7f, 0.0f, r * 0.7f, 0.0f);
    } else {
        int n = th == TH_SPRING ? 5 : 8;
        for (int i = 0; i < n; i++) {
            if (n == 5) g.FillEllipse(&b, r * 0.12f, -r * 0.36f, r * 0.88f, r * 0.72f); else g.FillEllipse(&b, r * 0.3f, -r * 0.17f, r * 0.7f, r * 0.34f);
            g.RotateTransform(360.0f / n);
        }
        SolidBrush m(n == 5 ? Color(255, 226, 90, 140) : Color(255, 255, 190, 40)); float q = n == 5 ? r * 0.2f : r * 0.34f; g.FillEllipse(&m, -q, -q, 2 * q, 2 * q);
    }
    g.Restore(st);
}

struct Look {
    Color skyA, skyB, panelA, panelB, farA, farB, nearA, orb, glow, treeA, treeB, accA, accB, ink;
    const wchar_t *name, *title, *sub, *amount, *wet;
};
static const Look& look(int i) {
    static const Look L[TH_N] = {
        { Color(255, 9, 14, 44), Color(255, 74, 92, 172), Color(255, 27, 40, 92), Color(255, 11, 17, 46), Color(255, 96, 116, 196), Color(255, 40, 56, 120), Color(255, 232, 240, 255),
          Color(255, 243, 247, 255), Color(120, 200, 215, 255), Color(255, 20, 32, 78), Color(255, 226, 236, 255), Color(255, 78, 190, 255), Color(255, 186, 160, 255), Color(255, 74, 128, 226),
          L"Зима", L"Снегопад", L"За окном идёт снег", L"Количество снега", L"За окном снег с дождём" },
        { Color(255, 62, 28, 84), Color(255, 244, 158, 184), Color(255, 96, 42, 92), Color(255, 40, 18, 52), Color(255, 206, 122, 172), Color(255, 120, 58, 116), Color(255, 255, 222, 232),
          Color(255, 255, 244, 236), Color(130, 255, 220, 210), Color(255, 232, 120, 164), Color(255, 255, 192, 214), Color(255, 255, 130, 176), Color(255, 206, 156, 255), Color(255, 226, 84, 140),
          L"Весна", L"Цветение сакуры", L"Кружатся розовые лепестки", L"Количество лепестков", L"Лепестки кружатся под дождём" },
        { Color(255, 16, 84, 142), Color(255, 255, 222, 150), Color(255, 26, 88, 78), Color(255, 10, 40, 48), Color(255, 120, 190, 130), Color(255, 44, 116, 88), Color(255, 172, 220, 96),
          Color(255, 255, 226, 110), Color(150, 255, 226, 130), Color(255, 46, 124, 62), Color(255, 118, 190, 84), Color(255, 255, 204, 64), Color(255, 108, 214, 128), Color(255, 240, 160, 20),
          L"Лето", L"Летний луг", L"Летят ромашки, лютики и васильки", L"Количество цветов", L"Цветы летят под дождём" },
        { Color(255, 64, 26, 46), Color(255, 250, 156, 78), Color(255, 98, 46, 34), Color(255, 42, 20, 24), Color(255, 206, 108, 66), Color(255, 118, 54, 42), Color(255, 238, 170, 78),
          Color(255, 255, 214, 140), Color(140, 255, 180, 90), Color(255, 196, 62, 36), Color(255, 246, 156, 46), Color(255, 255, 186, 66), Color(255, 240, 92, 62), Color(255, 224, 96, 30),
          L"Осень", L"Листопад", L"Падают осенние листья", L"Количество листьев", L"Листья падают под дождём" },
    };
    return L[i];
}

static void drawScene(Graphics& g, int th) {
    const Look& k = look(th); bool winter = th == TH_WINTER;
    { LinearGradientBrush b(PointF(0, 0), PointF(0, (float)UI_H + 1), k.panelA, k.panelB); g.FillRectangle(&b, 0, 0, UI_W, UI_H); }
    { LinearGradientBrush b(PointF(0, -1), PointF(0, 151), k.skyA, k.skyB); g.FillRectangle(&b, 0, 0, UI_W, 150); }
    if (winter) { glow(g, 120, 78, 130, Color(60, 80, 220, 200)); glow(g, 250, 60, 120, Color(46, 150, 120, 255)); }      // северное сияние
    if (th != TH_SUMMER) {
        uint32_t q = 77;
        for (int i = 0; i < (winter ? 46 : 22); i++) {
            q = q * 1664525u + 1013904223u; float x = (q >> 8) % UI_W; q = q * 1664525u + 1013904223u; float y = (q >> 8) % (winter ? 100 : 60); float r = 0.5f + (q >> 28) * 0.05f;
            SolidBrush b(Color((BYTE)(70 + (q >> 20 & 127)), 255, 255, 255)); g.FillEllipse(&b, x, y, r * 2, r * 2);
        }
    } else {
        SolidBrush c(Color(90, 255, 255, 255));                    // облака
        static const float C[][3] = { { 180, 82, 1 }, { 60, 88, 0.7f } };
        for (auto& o : C) { g.FillEllipse(&c, o[0], o[1], 46 * o[2], 15 * o[2]); g.FillEllipse(&c, o[0] + 12 * o[2], o[1] - 8 * o[2], 24 * o[2], 20 * o[2]); }
    }
    glow(g, 306, 58, 62, k.glow);
    { SolidBrush m(k.orb); g.FillEllipse(&m, 286, 38, 40, 40); }
    if (winter) { SolidBrush c(Color(255, 214, 224, 248)); g.FillEllipse(&c, 296, 46, 9, 9); g.FillEllipse(&c, 309, 58, 7, 7); g.FillEllipse(&c, 311, 45, 4, 4); }
    { GraphicsPath p; PointF t[] = { { -20, 118 }, { 50, 98 }, { 130, 114 }, { 220, 92 }, { 310, 112 }, { 390, 96 }, { 450, 108 } };
      p.AddCurve(t, 7, 0.6f); p.AddLine(450, 108, 450, 170); p.AddLine(450, 170, -20, 170);
      LinearGradientBrush b(PointF(0, 88), PointF(0, 172), k.farA, k.farB); g.FillPath(&b, &p); }
    static const float FAR_[][2] = { { 24, 24 }, { 42, 30 }, { 62, 22 }, { 188, 24 }, { 206, 32 }, { 226, 26 }, { 248, 22 }, { 372, 28 }, { 392, 34 } };
    for (auto& t : FAR_) if (winter) pine(g, t[0], 118, t[1], Color(255, 44, 60, 128), Color(150, 170, 190, 240));
        else crown(g, t[0], 119, t[1] * 0.85f, Color(150, k.treeA.GetR(), k.treeA.GetG(), k.treeA.GetB()), Color(110, k.treeB.GetR(), k.treeB.GetG(), k.treeB.GetB()));
    { GraphicsPath p; PointF t[] = { { -20, 126 }, { 70, 134 }, { 160, 120 }, { 260, 134 }, { 350, 122 }, { 450, 132 } };
      p.AddCurve(t, 6, 0.6f); p.AddLine(450, 132, 450, 178); p.AddLine(450, 178, -20, 178);
      auto at = [&](int a, int b) { return (BYTE)(a + (b - a) * 178 / UI_H); };                  // низ холма сливается с панелью
      LinearGradientBrush b(PointF(0, 116), PointF(0, 179), k.nearA, Color(255, at(k.panelA.GetR(), k.panelB.GetR()), at(k.panelA.GetG(), k.panelB.GetG()), at(k.panelA.GetB(), k.panelB.GetB())));
      g.FillPath(&b, &p); }
    static const float NEAR_[][3] = { { 96, 137, 46 }, { 124, 134, 34 }, { 318, 135, 40 }, { 348, 131, 54 }, { 378, 132, 36 } };
    for (auto& t : NEAR_) if (winter) pine(g, t[0], t[1], t[2], k.treeA, k.treeB); else crown(g, t[0], t[1], t[2], k.treeA, k.treeB);
}
// Дождь поверх пейзажа.
static void drawShower(Graphics& g) {
    { LinearGradientBrush b(PointF(0, -1), PointF(0, 151), Color(150, 30, 40, 66), Color(40, 60, 76, 110)); g.FillRectangle(&b, 0, 0, UI_W, 150); }
    uint32_t q = 5;
    for (int i = 0; i < 70; i++) {
        q = q * 1664525u + 1013904223u; float x = (q >> 8) % (UI_W + 20); q = q * 1664525u + 1013904223u; float y = (q >> 8) % 128, l = 8 + (q >> 28) * 0.7f;
        Pen p(Color((BYTE)(50 + (q >> 20 & 63)), 200, 224, 255), 1.1f); g.DrawLine(&p, x, y, x - l * 0.22f, y + l);
    }
}
static void drawIcon(Graphics& g, int i, float x, float y, int th, Color c) {
    if (i == 0) { glyph(g, th, x, y, 8, c); return; }
    Pen p(c, 1.6f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound);
    if (i == 1) {        // ветер
        g.DrawLine(&p, x - 8, y - 2, x + 3, y - 2); g.DrawArc(&p, x, y - 8, 6.0f, 6.0f, 200, 250);
        g.DrawLine(&p, x - 6, y + 2, x + 6, y + 2); g.DrawArc(&p, x + 3, y + 2, 5.0f, 5.0f, 270, 230);
        g.DrawLine(&p, x - 8, y + 6, x, y + 6);
    } else {             // наполовину прозрачный кружок
        g.DrawEllipse(&p, x - 7, y - 7, 14.0f, 14.0f); SolidBrush b(c); g.FillPie(&b, x - 7, y - 7, 14.0f, 14.0f, 90, 180);
    }
}

static void paintUi(Graphics& g) {
    const int th = g_theme; const Look& k = look(th);
    const Color white(255, 250, 250, 255), soft(190, 235, 235, 250), ice = th == TH_WINTER ? Color(255, 142, 214, 255) : k.accA;
    const wchar_t* SB = L"Segoe UI Semibold"; const wchar_t* RG = L"Segoe UI";
    g.SetSmoothingMode(SmoothingModeAntiAlias); g.SetPixelOffsetMode(PixelOffsetModeHalf); g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    g.ScaleTransform(g_ui1, g_ui1);
    const bool rain = g_rain, season = g_season; const int gl = season ? th : TH_N;
    drawScene(g, th); if (rain) drawShower(g);
    text(g, !season ? L"Дождь" : k.title, SB, 26, 18, 16, 260, white);
    text(g, g_paused ? L"На паузе" : !season ? L"Капли стекают по окнам" : rain ? k.wet : k.sub, RG, 13, 20, 50, 262, Color(225, 240, 240, 255));

    for (int i = 0; i <= TH_N; i++) {                                 // последняя плитка — дождь
        const RectF& r = EL[E_T0 + i]; float h = g_hov[E_T0 + i]; bool on = i == TH_N ? rain : season && i == th; const Look& q = look(i % TH_N);
        if (on) {
            GraphicsPath p; rounded(p, r, 14);
            LinearGradientBrush b(PointF(r.X, r.Y - 1), PointF(r.X, r.Y + r.Height + 1), Color(210, q.accA.GetR(), q.accA.GetG(), q.accA.GetB()), Color(150, q.ink.GetR(), q.ink.GetG(), q.ink.GetB()));
            g.FillPath(&b, &p); Pen pn(Color(200, 255, 255, 255), 1.4f); g.DrawPath(&pn, &p);
        } else card(g, r, 14, Color((BYTE)(60 + 30 * h), 20, 16, 40), Color((BYTE)(40 + 60 * h), 255, 255, 255));
        glyph(g, i, r.X + r.Width / 2, r.Y + 28, 13 + h, on ? white : i == TH_SUMMER ? white : q.accA);
        if (i == TH_N) { Pen p(white, 2); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound); float x = r.X - 11, y = r.Y + 37; g.DrawLine(&p, x - 4.5f, y, x + 4.5f, y); g.DrawLine(&p, x, y - 4.5f, x, y + 4.5f); }
        text(g, i == TH_N ? L"Дождь" : q.name, on ? SB : RG, 13, r.X, r.Y + 47, r.Width, white, StringAlignmentCenter);
    }

    text(g, !rain ? L"Дождь можно добавить к любому сезону" : season ? L"Нажмите сезон ещё раз, чтобы оставить только дождь" : L"Выберите сезон, чтобы добавить его к дождю",
        RG, 12, 20, 235, 380, soft, StringAlignmentCenter);

    wchar_t both[64]; wsprintfW(both, L"%s и дождя", k.amount);
    for (int i = 0; i < 3; i++) {
        const RectF& r = EL[i]; int v = (int)*SLIDERS[i].value; float h = g_hov[i];
        card(g, r, 14, Color((BYTE)(20 + 12 * h), 255, 255, 255), Color((BYTE)(26 + 30 * h), 190, 210, 255));
        drawIcon(g, i, r.X + 24, r.Y + 21, gl, ice);
        text(g, i == 0 ? !season ? L"Сила дождя" : rain ? both : k.amount : SLIDERS[i].title, RG, 14, r.X + 42, r.Y + 11, 250, white);
        wchar_t b[8]; wsprintfW(b, L"%d%%", v);
        text(g, b, SB, 15, r.X + 280, r.Y + 10, 84, ice, StringAlignmentFar);
        float y = r.Y + 53, x = TRACK_L + (TRACK_R - TRACK_L) * v / 100;
        Pen bg(Color(60, 255, 255, 255), 6); bg.SetStartCap(LineCapRound); bg.SetEndCap(LineCapRound); g.DrawLine(&bg, TRACK_L, y, TRACK_R, y);
        if (v > 0) {
            LinearGradientBrush lb(PointF(TRACK_L - 5, 0), PointF(TRACK_R + 5, 0), k.accA, k.accB);
            Pen fg(&lb, 6); fg.SetStartCap(LineCapRound); fg.SetEndCap(LineCapRound); g.DrawLine(&fg, TRACK_L, y, x, y);
        }
        glow(g, x, y, 17 + 5 * h, Color((BYTE)(110 + 70 * h), k.accA.GetR(), k.accA.GetG(), k.accA.GetB()));
        SolidBrush w(white); g.FillEllipse(&w, x - 10, y - 10, 20.0f, 20.0f);
        glyph(g, gl, x, y, 6.6f, k.ink);
    }

    card(g, RectF(20, 500, 380, 42 * TOG), 14, Color(20, 255, 255, 255), Color(26, 190, 210, 255));
    { Pen p(Color(26, 190, 210, 255), 1); for (int y = 542; y <= 668; y += 42) g.DrawLine(&p, 36, y, 384, y); }
    static wchar_t ver[64];
    if (!ver[0]) wsprintfW(ver, HAS_REPO ? L"сейчас версия 1.0.%d" : L"локальная сборка 1.0.%d не обновляется", SNOW_BUILD);
    static const wchar_t* T[TOG][2] = { { L"Скапливать на панели задач", L"или внизу экрана, если панель скрыта" }, { L"Запускать вместе с Windows", L"с правами администратора" }, { L"Экономный режим", L"30 кадров в секунду, меньше нагрузка" },
        { L"Не показывать на скриншотах", L"а также на записи и демонстрации экрана" }, { L"Обновлять автоматически", ver } };
    for (int i = 0; i < TOG; i++) {
        const RectF& r = EL[E_PILE + i]; float t = g_tog[i], h = g_hov[E_PILE + i];
        text(g, T[i][0], RG, 14, r.X + 14, r.Y + 3, 290, white); text(g, T[i][1], RG, 12, r.X + 14, r.Y + 21, 290, soft);
        RectF s(r.X + 320, r.Y + 9, 44, 24);
        GraphicsPath p; rounded(p, s, 12);
        SolidBrush off(Color((BYTE)(50 + 30 * h), 255, 255, 255)); g.FillPath(&off, &p);
        if (t > 0) { LinearGradientBrush on(PointF(s.X - 1, 0), PointF(s.X + 45, 0), Color((BYTE)(255 * t), k.accA.GetR(), k.accA.GetG(), k.accA.GetB()), Color((BYTE)(255 * t), k.accB.GetR(), k.accB.GetG(), k.accB.GetB())); g.FillPath(&on, &p); }
        SolidBrush w(white); g.FillEllipse(&w, s.X + 3 + 20 * t, s.Y + 3, 18.0f, 18.0f);
    }

    const wchar_t* B[3] = { g_paused ? L"Продолжить" : L"Пауза", L"Стряхнуть", L"Выход" };
    for (int i = 0; i < 3; i++) {
        int e = E_PAUSE + i; RectF r = EL[e]; float h = g_hov[e];
        if (g_down == e) r.Y += 1;
        if (i == 0) {
            GraphicsPath p; rounded(p, r, 13);
            LinearGradientBrush b(PointF(r.X - 1, 0), PointF(r.X + r.Width + 1, 0), k.ink, Color(255, k.accB.GetR() * 3 / 4, k.accB.GetG() * 3 / 4, k.accB.GetB() * 3 / 4));
            g.FillPath(&b, &p); SolidBrush hi(Color((BYTE)(40 * h), 255, 255, 255)); g.FillPath(&hi, &p);
        } else card(g, r, 13, Color((BYTE)(26 + 26 * h), 255, 255, 255), Color((BYTE)(40 + 40 * h), 190, 210, 255));
        text(g, B[i], SB, 14, r.X, r.Y + 9, r.Width, white, StringAlignmentCenter);
    }

    for (int e = E_MIN; e <= E_CLOSE; e++) {
        const RectF& r = EL[e]; float cx = r.X + 13, cy = r.Y + 13;
        SolidBrush b(e == E_CLOSE ? Color((BYTE)(40 + 180 * g_hov[e]), 240, 100, 130) : Color((BYTE)(40 + 60 * g_hov[e]), 255, 255, 255)); g.FillEllipse(&b, r);
        Pen p(white, 1.5f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound);
        if (e == E_MIN) g.DrawLine(&p, cx - 4, cy, cx + 4, cy);
        else { g.DrawLine(&p, cx - 3.5f, cy - 3.5f, cx + 3.5f, cy + 3.5f); g.DrawLine(&p, cx + 3.5f, cy - 3.5f, cx - 3.5f, cy + 3.5f); }
    }
    if (g_kbd) { RectF r = EL[g_focus]; r.Inflate(2, 2); GraphicsPath p; rounded(p, r, 14); Pen pn(ice, 1.6f); g.DrawPath(&pn, &p); }
}

// ---------- события ----------
static LRESULT CALLBACK uiProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); RECT r; GetClientRect(h, &r);
        HDC mem = CreateCompatibleDC(dc); HBITMAP bmp = CreateCompatibleBitmap(dc, r.right, r.bottom); HGDIOBJ old = SelectObject(mem, bmp);
        { Graphics g(mem); paintUi(g); }
        BitBlt(dc, 0, 0, r.right, r.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old); DeleteObject(bmp); DeleteDC(mem); EndPaint(h, &ps);
        return 0; }
    case WM_TIMER: {
        bool busy = false;
        auto ease = [&](float& v, float to) { v += (to - v) * 0.28f; if (fabsf(to - v) < 0.01f) v = to; else busy = true; };
        for (int i = 0; i < E_N; i++) ease(g_hov[i], i == g_hot || i == g_down);
        for (int i = 0; i < TOG; i++) ease(g_tog[i], isOn(E_PILE + i));
        if (!busy) KillTimer(h, 1);
        repaint(); return 0; }
    case WM_NCHITTEST: {
        POINT p = { (short)LOWORD(l), (short)HIWORD(l) }; ScreenToClient(h, &p);
        return hit(MAKELPARAM(p.x, p.y)) < 0 && g_down < 0 ? HTCAPTION : HTCLIENT; }      // тащить можно за любое свободное место
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT) { SetCursor(LoadCursorW(nullptr, IDC_HAND)); return TRUE; }
        break;
    case WM_MOUSEMOVE: {
        if (g_down >= 0 && g_down <= E_S2) slideTo(g_down, l);
        int n = hit(l);
        if (n != g_hot) { g_hot = n; TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, h, 0 }; TrackMouseEvent(&t); wake(); }
        return 0; }
    case WM_MOUSELEAVE: g_hot = -1; wake(); return 0;
    case WM_LBUTTONDOWN:
        g_down = hit(l); g_kbd = false;
        if (g_down >= 0) { g_focus = g_down; SetCapture(h); if (g_down <= E_S2) slideTo(g_down, l); }
        wake(); return 0;
    case WM_LBUTTONUP: {
        int e = g_down; g_down = -1; ReleaseCapture(); wake();
        if (e > E_S2 && hit(l) == e) activate(e); else if (e >= 0 && e <= E_S2) save();
        return 0; }
    case WM_CAPTURECHANGED: g_down = -1; return 0;
    case WM_MOUSEWHEEL: {
        POINT p = { (short)LOWORD(l), (short)HIWORD(l) }; ScreenToClient(h, &p);
        int e = hit(MAKELPARAM(p.x, p.y));
        if (e >= 0 && e <= E_S2) setSlider(e, *SLIDERS[e].value + ((short)HIWORD(w) > 0 ? 2 : -2));
        return 0; }
    case WM_KEYDOWN: {
        if (w == VK_ESCAPE) { DestroyWindow(h); return 0; }
        int d = w == VK_RIGHT || w == VK_UP ? 1 : w == VK_LEFT || w == VK_DOWN ? -1 : w == VK_PRIOR ? 10 : w == VK_NEXT ? -10 : 0;
        if (w == VK_TAB) { if (g_kbd) g_focus = (g_focus + (GetKeyState(VK_SHIFT) < 0 ? E_N - 1 : 1)) % E_N; g_kbd = true; repaint(); }
        else if (d && g_focus <= E_S2) setSlider(g_focus, *SLIDERS[g_focus].value + d);
        else if ((w == VK_SPACE || w == VK_RETURN) && g_focus > E_S2 && g_kbd) activate(g_focus);
        return 0; }
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: save(); g_ui = nullptr; g_hot = g_down = -1; return 0;
    case WM_NCDESTROY: GdiplusShutdown(g_gdip); break;
    }
    return DefWindowProcW(h, m, w, l);
}

static void showUi() {
    if (g_ui) { if (IsIconic(g_ui)) ShowWindow(g_ui, SW_RESTORE); SetForegroundWindow(g_ui); return; }
    GdiplusStartupInput in; if (GdiplusStartup(&g_gdip, &in, nullptr) != Ok) return;
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    g_ui1 = fminf(g_scale, (wa.bottom - wa.top - 8) / (float)UI_H);
    int W = (int)(UI_W * g_ui1), H = (int)(UI_H * g_ui1);
    g_autoOn = autostartOn(); g_kbd = false; g_focus = E_S0;
    memset(g_hov, 0, sizeof g_hov); for (int i = 0; i < TOG; i++) g_tog[i] = isOn(E_PILE + i);
    g_ui = CreateWindowExW(WS_EX_APPWINDOW, UI_CLASS, L"Снегопад", WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX,
        (wa.left + wa.right - W) / 2, (wa.top + wa.bottom - H) / 2, W, H, nullptr, nullptr, g_inst, nullptr);
    DWORD round = 2; DwmSetWindowAttribute(g_ui, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof round);
    MARGINS mg = { 0, 0, 0, 1 }; DwmExtendFrameIntoClientArea(g_ui, &mg);      // системная тень
    ShowWindow(g_ui, SW_SHOW); SetForegroundWindow(g_ui);
}
