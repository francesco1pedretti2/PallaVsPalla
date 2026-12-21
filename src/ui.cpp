#include "ui.hpp"
#include "rlgl.h"
#include "font_data.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int g_palIdx = 0;

namespace Pal {
    void SetTheme(int idx) {
        g_palIdx = ((idx % 6) + 6) % 6;
        switch (g_palIdx) {
            case 0: // CYAN
                Bg0={5,5,8,255}; Bg1={8,18,26,255}; Panel={5,14,22,226}; PanelHi={12,26,38,242};
                Cyan={0,255,204,255}; Pink={255,0,127,255}; Blue={0,229,255,255}; Gold={255,170,0,255};
                Green={5,255,161,255}; Text={232,255,248,255}; Muted={138,205,194,255}; Dim={78,125,118,255};
                Border={0,255,204,160}; break;
            case 1: // MATRIX
                Bg0={2,10,2,255}; Bg1={4,22,6,255}; Panel={3,16,5,228}; PanelHi={8,30,12,242};
                Cyan={0,255,65,255}; Pink={80,255,80,255}; Blue={0,143,17,255}; Gold={140,255,80,255};
                Green={0,255,65,255}; Text={220,255,224,255}; Muted={115,205,125,255}; Dim={60,120,68,255};
                Border={0,255,65,160}; break;
            case 2: // AMBER
                Bg0={12,8,0,255}; Bg1={26,16,2,255}; Panel={18,11,2,228}; PanelHi={34,22,6,242};
                Cyan={255,170,0,255}; Pink={255,60,10,255}; Blue={255,102,0,255}; Gold={255,255,0,255};
                Green={255,200,30,255}; Text={255,246,214,255}; Muted={218,175,100,255}; Dim={136,102,48,255};
                Border={255,170,0,165}; break;
            case 3: // BLUEY
                Bg0={0,0,0,255}; Bg1={4,20,24,255}; Panel={4,14,18,228}; PanelHi={10,28,34,242};
                Cyan={0,188,200,255}; Pink={67,205,180,255}; Blue={5,255,161,255}; Gold={103,255,207,255};
                Green={5,255,161,255}; Text={228,255,252,255}; Muted={130,200,198,255}; Dim={70,118,120,255};
                Border={0,188,200,165}; break;
            case 4: // GOLD
                Bg0={18,14,3,255}; Bg1={36,28,6,255}; Panel={24,18,5,228}; PanelHi={44,34,10,242};
                Cyan={255,215,0,255}; Pink={255,248,220,255}; Blue={212,160,20,255}; Gold={255,215,0,255};
                Green={255,230,90,255}; Text={255,250,226,255}; Muted={224,200,130,255}; Dim={145,124,68,255};
                Border={255,215,0,175}; break;
            case 5: // BLOOD
                Bg0={10,0,2,255}; Bg1={28,4,8,255}; Panel={20,4,8,228}; PanelHi={40,10,16,242};
                Cyan={255,0,68,255}; Pink={255,85,119,255}; Blue={180,20,50,255}; Gold={255,204,0,255};
                Green={255,95,120,255}; Text={255,232,238,255}; Muted={218,140,156,255}; Dim={136,70,84,255};
                Border={255,0,68,175}; break;
        }
    }
    int ThemeIdx() { return g_palIdx; }
    const char* ThemeName(int idx) {
        static const char* n[6] = { "CYAN", "MATRIX", "AMBER", "BLUEY", "GOLD", "BLOOD" };
        return n[((idx % 6) + 6) % 6];
    }
}

static float Cl01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
static unsigned char Cb(float v) { return (unsigned char)(v < 0.0f ? 0.0f : (v > 255.0f ? 255.0f : v)); }
static float Rn(Rectangle r, float radius) {
    float pxR = std::min(radius, 5.0f); // stile arcade pixelato / bordi netti!
    float m = std::min(r.width, r.height) * 0.5f;
    return m <= 0.0f ? 0.0f : std::min(1.0f, pxR / m);
}
static float Sp(float sz) { return sz * 0.04f; }

Color Mix(Color a, Color b, float t) {
    t = Cl01(t);
    return { Cb(a.r + (b.r - a.r) * t), Cb(a.g + (b.g - a.g) * t), Cb(a.b + (b.b - a.b) * t), Cb(a.a + (b.a - a.a) * t) };
}
Color Lighten(Color c, float f) {
    if (f >= 1.0f) { float t = f - 1.0f; return { Cb(c.r + (255 - c.r) * t), Cb(c.g + (255 - c.g) * t), Cb(c.b + (255 - c.b) * t), c.a }; }
    return { Cb(c.r * f), Cb(c.g * f), Cb(c.b * f), c.a };
}
Color Fade2(Color c, float a) { return { c.r, c.g, c.b, Cb(a * 255.0f) }; }

static Font LoadMemFont(const unsigned char* data, unsigned int size) {
    std::vector<int> cps;
    for (int c = 32; c <= 126; c++) cps.push_back(c);
    for (int c = 160; c <= 255; c++) cps.push_back(c);
    Font f = LoadFontFromMemory(".ttf", data, (int)size, 36, cps.data(), (int)cps.size());
    if (f.texture.id > 0) SetTextureFilter(f.texture, TEXTURE_FILTER_BILINEAR);
    return f;
}

void UI::Init() {
    font = LoadMemFont(kFontRegularData, kFontRegularSize);
    bold = LoadMemFont(kFontBoldData, kFontBoldSize);
    fontsLoaded = (font.texture.id > 0 && bold.texture.id > 0);
    Image im = GenImageGradientRadial(128, 128, 0.0f, WHITE, { 255, 255, 255, 0 });
    glow = LoadTextureFromImage(im);
    UnloadImage(im);
    SetTextureFilter(glow, TEXTURE_FILTER_BILINEAR);
    Pal::SetTheme(0);
}
void UI::Unload() {
    if (fontsLoaded) { UnloadFont(font); UnloadFont(bold); fontsLoaded = false; }
    if (glow.id > 0) { UnloadTexture(glow); glow = {}; }
}
void UI::Begin(const InputState& input, float virtW, float uiScale) {
    in = input; W = virtW; scale = uiScale; enabled = true;
}

Vector2 UI::Measure(const char* s, float sz, bool b) const {
    if (!s || !s[0]) return { 0, sz };
    if (!fontsLoaded) return { (float)MeasureText(s, (int)sz), sz };
    return MeasureTextEx(b ? bold : font, s, sz, Sp(sz));
}
void UI::Text(const char* s, float x, float y, float sz, Color c, bool b) const {
    if (!s || !s[0]) return;
    if (!fontsLoaded) { DrawText(s, (int)x, (int)y, (int)sz, c); return; }
    DrawTextEx(b ? bold : font, s, { x, y }, sz, Sp(sz), c);
}
void UI::TextC(const char* s, float cx, float cy, float sz, Color c, bool b) const {
    Vector2 m = Measure(s, sz, b);
    Text(s, cx - m.x * 0.5f, cy - m.y * 0.5f, sz, c, b);
}
void UI::TextR(const char* s, float rx, float y, float sz, Color c, bool b) const {
    Vector2 m = Measure(s, sz, b);
    Text(s, rx - m.x, y, sz, c, b);
}
void UI::TextOut(const char* s, float cx, float cy, float sz, Color c, float th) const {
    Vector2 m = Measure(s, sz, true);
    float x = cx - m.x * 0.5f, y = cy - m.y * 0.5f;
    Color sh = { 0, 0, 0, Cb(c.a * 0.9f) };
    Text(s, x - th, y, sz, sh, true); Text(s, x + th, y, sz, sh, true);
    Text(s, x, y - th, sz, sh, true); Text(s, x, y + th, sz, sh, true);
    Text(s, x, y, sz, c, true);
}
void UI::GlitchText(const char* s, float x, float y, float sz, Color mainCol, float t) const {
    if (!s || !s[0]) return;
    float j1 = (sinf(t * 17.0f) > 0.85f) ? 2.5f : 1.4f;
    float j2 = (cosf(t * 13.0f) > 0.82f) ? -2.2f : -1.2f;
    Text(s, x + j1, y, sz, Fade2(Pal::Pink, 0.72f), true);
    Text(s, x + j2, y, sz, Fade2(Pal::Blue, 0.68f), true);
    Text(s, x, y, sz, mainCol, true);
}
void UI::GlitchTextC(const char* s, float cx, float cy, float sz, Color mainCol, float t) const {
    Vector2 m = Measure(s, sz, true);
    GlitchText(s, cx - m.x * 0.5f, cy - m.y * 0.5f, sz, mainCol, t);
}

std::string UI::Fit(const std::string& s, float maxW, float sz, bool b) const {
    if (Measure(s.c_str(), sz, b).x <= maxW) return s;
    std::string out = s;
    while (!out.empty()) {
        size_t k = out.size() - 1;
        while (k > 0 && ((unsigned char)out[k] & 0xC0) == 0x80) k--;
        out.erase(k);
        std::string cand = out + "..";
        if (Measure(cand.c_str(), sz, b).x <= maxW) return cand;
    }
    return "";
}

float UI::Wrap(const std::string& text, float x, float y, float maxW, float sz, Color c, bool draw, bool b, int maxLines) const {
    if (text.empty()) return 0;
    float lh = sz * 1.28f; int lines = 0; size_t i = 0, n = text.size();
    while (i < n) {
        if (maxLines > 0 && lines >= maxLines) break;
        size_t nl = text.find('\n', i); size_t end = (nl == std::string::npos) ? n : nl;
        std::string para = text.substr(i, end - i);
        size_t p = 0;
        if (para.empty()) { lines++; }
        while (p < para.size()) {
            if (maxLines > 0 && lines >= maxLines) break;
            size_t lastSpace = std::string::npos, k = p;
            while (k < para.size()) {
                if (para[k] == ' ') lastSpace = k;
                size_t step = ((unsigned char)para[k] >= 0xF0) ? 4 : ((unsigned char)para[k] >= 0xE0) ? 3 : ((unsigned char)para[k] >= 0xC0) ? 2 : 1;
                std::string sub = para.substr(p, k + step - p);
                if (Measure(sub.c_str(), sz, b).x > maxW && k > p) break;
                k += step;
            }
            size_t cut = k;
            if (k < para.size() && lastSpace != std::string::npos && lastSpace > p) cut = lastSpace;
            std::string ln = para.substr(p, cut - p);
            if (draw) Text(ln.c_str(), x, y + lines * lh, sz, c, b);
            lines++; p = cut; while (p < para.size() && para[p] == ' ') p++;
        }
        i = (nl == std::string::npos) ? n : nl + 1;
    }
    return lines * lh;
}

void UI::Shadow(Rectangle r, float radius, float spread, unsigned char alpha) const {
    Rectangle s = { r.x - spread * 0.5f, r.y + 3, r.width + spread, r.height + spread * 0.4f };
    DrawRectangleRounded(s, Rn(s, radius + spread * 0.3f), 4, { 0, 0, 0, alpha });
}

void UI::Panel(Rectangle r, float radius, Color fill, Color border, float bw, bool shadow) const {
    float rn = Rn(r, radius);
    if (shadow) {
        // Bagliore neon esterno arcade (stile Music Engine glass-surface)
        DrawRectangleRoundedLinesEx({ r.x - 1.5f, r.y - 1.5f, r.width + 3, r.height + 3 }, rn, 4, 2.0f, Fade2(border, 0.22f));
    }
    DrawRectangleRounded(r, rn, 4, fill);
    // Luce speculare sottile in alto (.specular-highlight)
    if (r.height > 28 && r.width > 40) {
        DrawRectangle((int)(r.x + 6), (int)(r.y + 2), (int)(r.width - 12), std::min(14, (int)(r.height * 0.22f)), { 255, 255, 255, 16 });
    }
    // Griglia puntini pixel sottile (.pixel-grid) su pannelli grandi
    if (shadow && r.width >= 120 && r.height >= 70) {
        Color dot = Fade2(border, 0.08f);
        for (int py = (int)r.y + 8; py < (int)(r.y + r.height - 6); py += 12)
            for (int px = (int)r.x + 8; px < (int)(r.x + r.width - 6); px += 12)
                DrawRectangle(px, py, 2, 2, dot);
    }
    if (bw > 0.0f) DrawRectangleRoundedLinesEx(r, rn, 4, std::max(1.5f, bw), border);
}

void UI::Pill(Rectangle r, const char* label, Color bg, Color fg, float sz) const {
    DrawRectangleRounded(r, Rn(r, 3.0f), 2, bg);
    DrawRectangleRoundedLinesEx(r, Rn(r, 3.0f), 2, 1.0f, Fade2(WHITE, 0.25f));
    TextC(label, r.x + r.width * 0.5f, r.y + r.height * 0.5f, sz, fg, true);
}

void UI::Bar(Rectangle r, float t, Color fill, Color back) const {
    t = Cl01(t);
    DrawRectangle((int)r.x, (int)r.y, (int)r.width, (int)r.height, back);
    DrawRectangleLinesEx(r, 1.0f, Fade2(fill, 0.45f));
    if (t > 0.01f) {
        int fw = std::max(2, (int)((r.width - 2) * t));
        DrawRectangle((int)r.x + 1, (int)r.y + 1, fw, std::max(1, (int)r.height - 2), fill);
    }
}

void UI::Heart(float cx, float cy, float s, Color c) const {
    // Cuore pixel-arcade croccante
    DrawCircleV({ cx - s * 0.45f, cy - s * 0.2f }, s * 0.52f, c);
    DrawCircleV({ cx + s * 0.45f, cy - s * 0.2f }, s * 0.52f, c);
    DrawTriangle({ cx - s * 0.92f, cy - s * 0.05f }, { cx, cy + s * 0.98f }, { cx + s * 0.92f, cy - s * 0.05f }, c);
}

void UI::Orb(float cx, float cy, float r, Color c) const {
    DrawCircleV({ cx, cy }, r * 1.18f, Fade2(c, 0.24f));
    DrawCircleGradient((int)(cx - r * 0.2f), (int)(cy - r * 0.2f), r, Lighten(c, 1.45f), Lighten(c, 0.55f));
    DrawRing({ cx, cy }, r - 1.2f, r + 0.6f, 0, 360, 28, Fade2(WHITE, 0.45f));
}

bool UI::Inside(Rectangle r, Vector2 p) const { return p.x >= r.x && p.x <= r.x + r.width && p.y >= r.y && p.y <= r.y + r.height; }
bool UI::Held(Rectangle r) const { return enabled && in.down && Inside(r, in.pressPos); }
bool UI::Click(Rectangle r) const { return enabled && in.released && in.dragDist < 14.0f && Inside(r, in.pressPos) && Inside(r, in.pos); }

bool UI::Button(Rectangle r, const char* label, Color base, Color text, float sz, bool disabled) const {
    bool held = !disabled && Held(r);
    Rectangle q = r; if (held) q.y += 2;
    Color fill = disabled ? Fade2(Pal::Panel, 0.55f) : (held ? Lighten(base, 1.22f) : base);
    Color bd = disabled ? Fade2(Pal::Dim, 0.4f) : Lighten(base, 1.55f);
    if (base.r < 45 && base.g < 45 && base.b < 65 && !disabled) bd = held ? Pal::Pink : Pal::Border;
    Panel(q, 4.0f, fill, bd, held ? 2.4f : 1.6f, false);
    if (!disabled && held) DrawRectangleLinesEx({ q.x - 1, q.y - 1, q.width + 2, q.height + 2 }, 1.5f, Fade2(Pal::Pink, 0.55f));
    TextC(Fit(label ? label : "", q.width - 14, sz, true).c_str(), q.x + q.width * 0.5f, q.y + q.height * 0.5f, sz, disabled ? Pal::Dim : text, true);
    return !disabled && Click(r);
}

bool UI::Chip(Rectangle r, const char* label, Color accent, bool active, float sz) const {
    bool held = Held(r);
    Color fill = active ? accent : (held ? Fade2(accent, 0.28f) : Color{ 8, 14, 24, 225 });
    Color fg = active ? Color{ 8, 10, 16, 255 } : accent;
    DrawRectangleRounded(r, Rn(r, 3.0f), 2, fill);
    DrawRectangleRoundedLinesEx(r, Rn(r, 3.0f), 2, active ? 2.0f : 1.3f, active ? Lighten(accent, 1.35f) : Fade2(accent, 0.85f));
    TextC(Fit(label ? label : "", r.width - 10, sz, true).c_str(), r.x + r.width * 0.5f, r.y + r.height * 0.5f, sz, fg, true);
    return Click(r);
}

bool UI::Slider(Rectangle r, float& v, float mn, float mx, Color accent, bool integer) const {
    Rectangle track = { r.x, r.y + r.height * 0.5f - 5, r.width, 10 };
    DrawRectangle((int)track.x, (int)track.y, (int)track.width, (int)track.height, { 6, 10, 18, 255 });
    DrawRectangleLinesEx(track, 1.0f, Fade2(accent, 0.6f));
    float t = (mx > mn) ? Cl01((v - mn) / (mx - mn)) : 0.0f;
    DrawRectangle((int)track.x + 1, (int)track.y + 1, std::max(0, (int)((track.width - 2) * t)), (int)track.height - 2, accent);
    float kx = track.x + track.width * t;
    DrawRectangle((int)(kx - 5), (int)(r.y + r.height * 0.5f - 11), 10, 22, Pal::Pink);
    DrawRectangleLines((int)(kx - 5), (int)(r.y + r.height * 0.5f - 11), 10, 22, WHITE);
    if (enabled && in.down && Inside({ r.x - 10, r.y - 6, r.width + 20, r.height + 12 }, in.pressPos)) {
        float nt = Cl01((in.pos.x - track.x) / std::max(1.0f, track.width));
        float nv = mn + nt * (mx - mn);
        if (integer) nv = std::floor(nv + 0.5f);
        if (std::fabs(nv - v) > 0.0001f) { v = nv; return true; }
    }
    return false;
}

void UI::ScissorBegin(Rectangle r) const {
    rlDrawRenderBatchActive();
    int sh = std::max(1, GetScreenHeight());
    float f = (float)GetRenderHeight() / (float)sh;
    int rh = GetRenderHeight();
    int x = (int)(r.x * scale * f);
    int w = std::max(1, (int)(r.width * scale * f));
    int h = std::max(1, (int)(r.height * scale * f));
    int y = rh - (int)((r.y + r.height) * scale * f);
    rlEnableScissorTest(); rlScissor(x, y, w, h);
}
void UI::ScissorEnd() const { rlDrawRenderBatchActive(); rlDisableScissorTest(); }