#include "render.hpp"
#include "rlgl.h"
#include <cmath>
#include <cstdio>
#include <vector>

#ifndef PI
#define PI 3.14159265358979323846f
#endif

static Color MixC(Color a, Color b, float t) {
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    return { (unsigned char)(a.r + (b.r - a.r) * t), (unsigned char)(a.g + (b.g - a.g) * t), (unsigned char)(a.b + (b.b - a.b) * t), (unsigned char)(a.a + (b.a - a.a) * t) };
}
static Color Alp(Color c, float a) { return { c.r, c.g, c.b, (unsigned char)(a * 255.0f) }; }

// Scritte fluttuanti in stile Music Engine (script.js)
struct FloatWord { const char* w; float x, y, vx, vy, sz; int colIdx; bool init; };
static FloatWord g_words[] = {
    {"01001",0,0,28,20,17,0,false}, {"CYBER",0,0,-24,18,18,1,false}, {"PIXEL",0,0,20,-22,19,2,false},
    {"GLITCH",0,0,-26,-16,20,0,false}, {"PALLA",0,0,22,25,22,1,false}, {"ARENA",0,0,-19,24,17,2,false},
    {"PYTHON",0,0,30,-18,18,0,false}, {"BOSS",0,0,-22,-24,20,1,false}, {"NEON",0,0,18,28,16,2,false},
    {"3D",0,0,-30,14,21,0,false}, {"CUBE",0,0,24,-28,17,1,false}, {"SHOWDOWN",0,0,-17,19,15,2,false},
    {"KO",0,0,26,16,22,1,false}, {"WIN",0,0,-28,-19,19,0,false}
};

void SetArenaTheme(int theme) { Pal::SetTheme(theme); }
void GfxInit() {}

Camera3D MakeArenaCamera(float shake) {
    Camera3D c{};
    float sx = (shake > 0) ? (((float)(rand() % 100) / 50.0f - 1.0f) * shake * 0.45f) : 0;
    float sz = (shake > 0) ? (((float)(rand() % 100) / 50.0f - 1.0f) * shake * 0.45f) : 0;
    c.position = { sx, 22.8f, 0.01f + sz };
    c.target = { sx * 0.4f, 0.0f, sz * 0.4f };
    c.up = { 0, 1, 0 };
    c.fovy = 42.0f;
    c.projection = CAMERA_PERSPECTIVE;
    return c;
}

Camera3D MakeShowdownCamera(Vector2 follow, float shake) {
    Camera3D c{};
    float sx = (shake > 0) ? (((float)(rand() % 100) / 50.0f - 1.0f) * shake * 0.45f) : 0;
    float sz = (shake > 0) ? (((float)(rand() % 100) / 50.0f - 1.0f) * shake * 0.45f) : 0;
    float fx = std::max(-6.5f, std::min(6.5f, follow.x));
    float fz = std::max(-6.5f, std::min(6.5f, follow.y));
    c.position = { fx + sx, 19.5f, fz + 5.2f + sz };
    c.target = { fx + sx * 0.3f, 0.0f, fz + sz * 0.3f };
    c.up = { 0, 1, 0 };
    c.fovy = 45.0f;
    c.projection = CAMERA_PERSPECTIVE;
    return c;
}

void DrawSprite(RenderTexture2D rt, Rectangle dst, Color tint) {
    Rectangle src = { 0, 0, (float)rt.texture.width, -(float)rt.texture.height };
    DrawTexturePro(rt.texture, src, dst, { 0, 0 }, 0.0f, tint);
}

void DrawBackdrop(const UI& ui, float t) {
    DrawRectangleGradientV(0, 0, (int)std::ceil(ui.W), (int)std::ceil(ui.H), Pal::Bg0, Pal::Bg1);
    Color gc = Alp(Pal::Cyan, 0.07f);
    for (int x = 0; x < (int)ui.W; x += 48) DrawRectangle(x, 0, 1, (int)ui.H, gc);
    for (int y = 0; y < (int)ui.H; y += 48) DrawRectangle(0, y, (int)ui.W, 1, gc);

    static float lastT = 0;
    float dt = (t > lastT && t - lastT < 0.2f) ? (t - lastT) : 0.016f;
    lastT = t;
    Color cols[3] = { Pal::Cyan, Pal::Pink, Pal::Blue };
    for (auto& w : g_words) {
        if (!w.init) {
            w.init = true;
            w.x = (float)(rand() % std::max(100, (int)ui.W - 120));
            w.y = (float)(rand() % std::max(100, (int)ui.H - 40));
        }
        w.x += w.vx * dt; w.y += w.vy * dt;
        float tw = ui.Measure(w.w, w.sz, true).x;
        if (w.x <= 4 || w.x + tw >= ui.W - 4) { w.vx *= -1; w.x = std::max(4.0f, std::min(ui.W - tw - 4, w.x)); }
        if (w.y <= 4 || w.y + w.sz >= ui.H - 4) { w.vy *= -1; w.y = std::max(4.0f, std::min(ui.H - w.sz - 4, w.y)); }
        ui.Text(w.w, w.x, w.y, w.sz, Alp(cols[w.colIdx % 3], 0.20f), true);
    }
}

void DrawVignette(const UI& ui, unsigned char alpha) {
    // CRT Scanlines (identiche a .crt-overlay in style.css)
    Color scan = { 0, 0, 0, (unsigned char)(std::min(55, (int)alpha / 2 + 12)) };
    for (int y = 0; y < (int)std::ceil(ui.H); y += 3) {
        DrawRectangle(0, y, (int)std::ceil(ui.W), 1, scan);
    }
    DrawRectangleGradientV(0, 0, (int)std::ceil(ui.W), 44, { 0, 0, 0, (unsigned char)(alpha / 2) }, { 0, 0, 0, 0 });
    DrawRectangleGradientV(0, (int)ui.H - 44, (int)std::ceil(ui.W), 44, { 0, 0, 0, 0 }, { 0, 0, 0, (unsigned char)(alpha / 2) });
}

static void DrawBall3D(const BallDef* def, const BallDef* fused, Vector2 p, float r, float angle, float look, float t, float sqX, float sqY, float flash, float alpha) {
    if (!def) return;
    Color col = (flash > 0) ? WHITE : Alp(def->color, alpha);
    Color ac = Alp(def->accentColor, alpha);
    float cy = r * sqY;
    DrawCylinder({ p.x, 0.02f, p.y }, r * 0.92f, r * 0.92f, 0.02f, 16, { 0, 0, 0, (unsigned char)(90 * alpha) });
    rlPushMatrix();
    rlTranslatef(p.x, cy, p.y);
    rlScalef(sqX, sqY, sqX);
    DrawSphere({ 0, 0, 0 }, r, col);
    if (def->pattern == 1) DrawCylinder({ 0, -r * 0.14f, 0 }, r * 1.05f, r * 1.05f, r * 0.28f, 18, ac);
    else if (def->pattern == 2) DrawSphere({ 0, r * 0.30f, 0 }, r * 0.48f, MixC(ac, WHITE, 0.35f));
    else if (def->pattern == 3) {
        for (int i = 0; i < 6; i++) { float a = angle * 0.3f + i * PI / 3.0f; DrawCube({ cosf(a) * r * 0.8f, 0, sinf(a) * r * 0.8f }, r * 0.24f, r * 0.56f, r * 0.24f, ac); }
    } else if (def->pattern == 4) DrawSphereWires({ 0, 0, 0 }, r * 1.03f, 8, 12, Alp(WHITE, 0.25f * alpha));
    // Highlight lucido stile biglia
    DrawSphere({ -r * 0.32f, r * 0.48f, -r * 0.26f }, r * 0.24f, { 255, 255, 255, (unsigned char)(115 * alpha) });
    rlPopMatrix();

    if (fused) DrawSphere({ p.x + r * 0.32f, cy, p.y }, r * 0.72f, Alp(fused->color, alpha * 0.9f));

    auto hasS = [&](const char* s) { return def->visualStyle == s || (fused && fused->visualStyle == s); };
    if (hasS("blade") || hasS("saw")) {
        int n = hasS("saw") ? 6 : 3;
        for (int i = 0; i < n; i++) { float a = angle * 1.6f + i * (2 * PI / n); DrawCube({ p.x + cosf(a) * (r + 0.52f), cy, p.y + sinf(a) * (r + 0.52f) }, 0.38f, 0.12f, 0.22f, Alp({ 220, 240, 255, 255 }, alpha)); }
    }
    if (hasS("orbit")) {
        for (int i = 0; i < 3; i++) { float a = angle * 1.2f + i * (2 * PI / 3.0f); DrawSphere({ p.x + cosf(a) * (r + 1.25f), cy, p.y + sinf(a) * (r + 1.25f) }, 0.34f, Alp(ac, alpha)); }
    }
    if (hasS("axe") || hasS("spear")) {
        float dist = hasS("spear") ? (r + 0.95f) : (r + 0.72f);
        DrawLine3D({ p.x, cy, p.y }, { p.x + cosf(angle) * dist, cy, p.y + sinf(angle) * dist }, WHITE);
        DrawCube({ p.x + cosf(angle) * dist, cy, p.y + sinf(angle) * dist }, 0.42f, 0.22f, 0.42f, Alp(col, alpha));
    }
    if (hasS("crown")) {
        DrawCylinder({ p.x, cy + r * 0.85f, p.y }, r * 0.52f, r * 0.48f, r * 0.22f, 10, { 255, 215, 0, 255 });
        for (int i = 0; i < 5; i++) { float a = i * (2 * PI / 5.0f) + angle * 0.3f; DrawCube({ p.x + cosf(a) * r * 0.4f, cy + r * 1.12f, p.y + sinf(a) * r * 0.4f }, 0.14f, 0.28f, 0.14f, { 255, 240, 130, 255 }); }
    }
    if (hasS("halo")) { DrawCircle3D({ p.x, cy + r * 1.25f + 0.08f * sinf(t * 5.0f), p.y }, r * 0.58f, { 1, 0, 0 }, 90.0f, { 255, 230, 75, 255 }); }
    if (hasS("horns")) { for (int s = -1; s <= 1; s += 2) DrawCylinderEx({ p.x + s * r * 0.45f, cy + r * 0.55f, p.y }, { p.x + s * r * 0.85f, cy + r * 1.1f, p.y }, r * 0.2f, 0.04f, 8, { 230, 40, 60, 255 }); }
    if (hasS("shield_ring")) { for (int i = 0; i < 3; i++) { float a = angle * 1.2f + i * (2 * PI / 3.0f); DrawCube({ p.x + cosf(a) * (r + 0.45f), cy, p.y + sinf(a) * (r + 0.45f) }, 0.18f, 0.65f, 0.55f, ac); } }
    if (hasS("staff")) {
        DrawLine3D({ p.x, cy, p.y }, { p.x + cosf(look) * (r + 1.0f), cy, p.y + sinf(look) * (r + 1.0f) }, { 168, 85, 247, 255 });
        DrawSphere({ p.x + cosf(look) * (r + 1.1f), cy, p.y + sinf(look) * (r + 1.1f) }, 0.26f, ac);
    }
    if (hasS("lightwing")) {
        for (int s = -1; s <= 1; s += 2) {
            float flap = sinf(t * 9.0f) * 0.25f;
            DrawCube({ p.x + cosf(look + s * 1.57f) * (r + 0.55f), cy + flap, p.y + sinf(look + s * 1.57f) * (r + 0.55f) }, 0.22f, 0.14f, 0.95f, { 255, 235, 110, 240 });
        }
    }
    if (hasS("mg")) { DrawCylinderEx({ p.x, cy, p.y }, { p.x + cosf(look) * (r + 0.8f), cy, p.y + sinf(look) * (r + 0.8f) }, 0.20f, 0.15f, 8, { 200, 220, 235, 255 }); }
    if (hasS("zone")) { DrawCircle3D({ p.x, 0.08f, p.y }, r * 2.8f, { 1, 0, 0 }, 90.0f, Alp(col, 0.55f * alpha)); }
}

void RenderBallSprite(const BallDef* def, RenderTexture2D rt, float angle, bool withBackground) {
    if (!def || rt.id == 0) return;
    BeginTextureMode(rt);
    ClearBackground(withBackground ? Pal::Bg1 : BLANK);
    Camera3D cam{}; cam.position = { 0, 2.3f, 4.4f }; cam.target = { 0, def->baseRadius * 0.72f, 0 }; cam.up = { 0, 1, 0 }; cam.fovy = 38.0f; cam.projection = CAMERA_PERSPECTIVE;
    BeginMode3D(cam);
    DrawBall3D(def, nullptr, { 0, 0 }, std::min(1.35f, def->baseRadius), angle, angle * 0.5f, angle, 1, 1, 0, 1.0f);
    EndMode3D();
    EndTextureMode();
}

void RenderArena3D(const ArenaMatch& m, const Camera3D& cam, float t, const AimInfo* aim) {
    BeginMode3D(cam);
    float bx = m.bounds.x, by = m.bounds.y, bw = m.bounds.width, bh = m.bounds.height;
    float cx = bx + bw * 0.5f, cz = by + bh * 0.5f;

    // Pavimento arena con griglia neon arcade
    DrawPlane({ cx, 0, cz }, { bw, bh }, MixC(Pal::Bg0, Pal::Bg1, 0.65f));
    Color gl = Alp(Pal::Cyan, m.showdown ? 0.12f : 0.18f);
    for (int i = 0; i <= (int)bw; i += (m.showdown ? 2 : 1)) DrawLine3D({ bx + i, 0.02f, by }, { bx + i, 0.02f, by + bh }, gl);
    for (int j = 0; j <= (int)bh; j += (m.showdown ? 2 : 1)) DrawLine3D({ bx, 0.02f, by + j }, { bx + bw, 0.02f, by + j }, gl);

    // Muri esterni luminosi
    Color wc = MixC(Pal::PanelHi, Pal::Cyan, 0.35f);
    float wh = 1.0f, wt = 0.45f;
    DrawCube({ cx, wh * 0.5f, by - wt * 0.5f }, bw + wt * 2, wh, wt, wc);
    DrawCube({ cx, wh * 0.5f, by + bh + wt * 0.5f }, bw + wt * 2, wh, wt, wc);
    DrawCube({ bx - wt * 0.5f, wh * 0.5f, cz }, wt, wh, bh, wc);
    DrawCube({ bx + bw + wt * 0.5f, wh * 0.5f, cz }, wt, wh, bh, wc);
    DrawLine3D({ bx, wh + 0.02f, by }, { bx + bw, wh + 0.02f, by }, Pal::Cyan);
    DrawLine3D({ bx, wh + 0.02f, by + bh }, { bx + bw, wh + 0.02f, by + bh }, Pal::Cyan);
    DrawLine3D({ bx, wh + 0.02f, by }, { bx, wh + 0.02f, by + bh }, Pal::Cyan);
    DrawLine3D({ bx + bw, wh + 0.02f, by }, { bx + bw, wh + 0.02f, by + bh }, Pal::Cyan);

    // Muri interni / ripari Showdown
    for (const auto& tw : m.tempWalls) {
        Color mc = (tw.team == -1) ? MixC({ 42, 54, 78, 255 }, Pal::Cyan, 0.18f) : tw.color;
        DrawCube({ tw.rect.x + tw.rect.width * 0.5f, 0.58f, tw.rect.y + tw.rect.height * 0.5f }, tw.rect.width, 1.16f, tw.rect.height, mc);
        DrawCubeWires({ tw.rect.x + tw.rect.width * 0.5f, 0.58f, tw.rect.y + tw.rect.height * 0.5f }, tw.rect.width, 1.16f, tw.rect.height, Alp(Pal::Cyan, 0.65f));
    }

    // Cespugli Showdown (Brawl Stars)
    for (const auto& b : m.bushes) {
        DrawCube({ b.rect.x + b.rect.width * 0.5f, 0.12f, b.rect.y + b.rect.height * 0.5f }, b.rect.width, 0.24f, b.rect.height, { 12, 118, 62, 190 });
        for (float px = b.rect.x + 0.5f; px < b.rect.x + b.rect.width; px += 1.0f)
            for (float pz = b.rect.y + 0.5f; pz < b.rect.y + b.rect.height; pz += 1.0f)
                DrawCube({ px, 0.28f + 0.05f * sinf(t * 3 + px + pz), pz }, 0.72f, 0.36f, 0.72f, { 28, 168, 86, 175 });
    }

    // Casse Power Cube
    for (const auto& bx2 : m.boxes) {
        DrawCube({ bx2.pos.x, 0.52f, bx2.pos.y }, 1.15f, 1.04f, 1.15f, { 186, 116, 42, 255 });
        DrawCubeWires({ bx2.pos.x, 0.52f, bx2.pos.y }, 1.17f, 1.06f, 1.17f, { 255, 220, 110, 255 });
        DrawCube({ bx2.pos.x, 0.52f, bx2.pos.y }, 0.55f, 1.08f, 0.55f, { 100, 255, 130, 140 });
    }

    // Power Cubes a terra (rotanti verdi!)
    for (const auto& cb : m.cubes) {
        float bob = 0.28f + 0.10f * sinf(t * 5.0f + cb.pos.x);
        rlPushMatrix();
        rlTranslatef(cb.pos.x, bob, cb.pos.y);
        rlRotatef(t * 140.0f, 0, 1, 0);
        rlRotatef(45.0f, 1, 0, 1);
        DrawCube({ 0, 0, 0 }, 0.42f, 0.42f, 0.42f, { 50, 255, 120, 255 });
        DrawCubeWires({ 0, 0, 0 }, 0.46f, 0.46f, 0.46f, WHITE);
        rlPopMatrix();
    }

    // Gas Tossico verde che si stringe (Showdown)
    if (m.showdown) {
        Color gasCol = { 30, 220, 65, 95 };
        float gr = m.gasRadius;
        DrawCircle3D({ 0, 0.18f, 0 }, gr, { 1, 0, 0 }, 90.0f, { 50, 255, 90, 240 });
        for (int s = 0; s < 32; s++) {
            float a = s * (2 * PI / 32.0f);
            float x = cosf(a) * (gr + 1.8f), z = sinf(a) * (gr + 1.8f);
            DrawCylinder({ x, 0.05f, z }, 2.2f, 2.2f, 1.6f, 8, gasCol);
        }
    }

    // Trappole e modelli 3D distinti (Torretta, Cannone, Lapide, Dado...)
    for (const auto& h : m.hazards) {
        if (h.type == HazardType::TURRET) {
            float a = t * 2.6f;
            DrawCylinder({ h.pos.x, 0.0f, h.pos.y }, 0.56f, 0.48f, 0.42f, 12, { 50, 62, 86, 255 });
            DrawSphere({ h.pos.x, 0.58f, h.pos.y }, 0.38f, { 248, 80, 90, 255 });
            DrawCylinderEx({ h.pos.x, 0.58f, h.pos.y }, { h.pos.x + cosf(a) * 0.85f, 0.58f, h.pos.y + sinf(a) * 0.85f }, 0.16f, 0.12f, 8, { 220, 232, 250, 255 });
        } else if (h.type == HazardType::CANNON) {
            float a = t * 1.4f;
            DrawCylinder({ h.pos.x, 0.0f, h.pos.y }, 0.62f, 0.56f, 0.38f, 12, { 42, 48, 62, 255 });
            DrawCylinder({ h.pos.x, 0.38f, h.pos.y }, 0.48f, 0.48f, 0.14f, 12, { 245, 158, 11, 255 });
            DrawCylinderEx({ h.pos.x, 0.62f, h.pos.y }, { h.pos.x + cosf(a) * 1.0f, 0.62f, h.pos.y + sinf(a) * 1.0f }, 0.24f, 0.22f, 10, { 84, 98, 124, 255 });
        } else if (h.type == HazardType::GRAVE_STONE) {
            float bob = 0.08f * sinf(t * 4.2f);
            DrawCube({ h.pos.x, 0.12f, h.pos.y }, 0.94f, 0.24f, 0.72f, { 80, 88, 104, 255 });
            DrawCube({ h.pos.x, 0.62f, h.pos.y }, 0.66f, 0.86f, 0.28f, { 128, 138, 158, 255 });
            DrawSphere({ h.pos.x, 1.28f + bob, h.pos.y }, 0.22f, { 150, 245, 215, 235 });
        } else if (h.type == HazardType::DICE || h.type == HazardType::WDC_CELL) {
            DrawCube({ h.pos.x, 0.45f, h.pos.y }, 0.82f, 0.82f, 0.82f, h.type == HazardType::DICE ? Color{ 235, 240, 250, 255 } : Color{ 245, 185, 25, 255 });
            DrawCubeWires({ h.pos.x, 0.45f, h.pos.y }, 0.84f, 0.84f, 0.84f, Pal::Pink);
        } else if (h.type == HazardType::BOMB) {
            float pulse = 1.0f + 0.15f * sinf(t * 16.0f);
            DrawSphere({ h.pos.x, 0.48f, h.pos.y }, 0.46f * pulse, h.val == 1 ? Color{ 96, 180, 255, 255 } : Color{ 255, 100, 40, 255 });
        } else if (h.type == HazardType::RAIL) {
            DrawCube({ h.pos.x, 0.10f, h.pos.y }, h.w, 0.18f, h.h, { 56, 215, 255, 190 });
        } else {
            Color hc = (h.type == HazardType::FROST) ? Color{ 125, 220, 255, 145 } : ((h.type == HazardType::ACID || h.type == HazardType::POTION_POISON) ? Color{ 130, 230, 40, 165 } : ((h.type == HazardType::POTION_HEAL) ? Color{ 40, 230, 120, 165 } : ((h.type == HazardType::SHACKLE) ? Color{ 255, 55, 115, 210 } : Color{ 130, 145, 165, 160 })));
            DrawCylinder({ h.pos.x, 0.04f, h.pos.y }, h.r, h.r, 0.10f, 16, hc);
        }
    }

    // Buchi neri
    for (const auto& bh2 : m.blackHoles) {
        DrawSphere({ bh2.pos.x, 0.45f, bh2.pos.y }, bh2.rad * 0.36f, BLACK);
        DrawCircle3D({ bh2.pos.x, 0.46f, bh2.pos.y }, bh2.rad * 0.58f, { 1, 0, 0 }, 90.0f, Pal::Purple);
    }

    // Scie, code, scie in volo, sfere
    for (const auto& f : m.fighters) {
        if (f.hp <= 0) continue;
        float alpha = 1.0f;
        if (m.showdown && f.team != 0 && f.inBush && !m.fighters.empty()) {
            float d = hypotf(f.pos.x - m.fighters[0].pos.x, f.pos.y - m.fighters[0].pos.y);
            if (d > 4.2f) alpha = 0.06f; // invisibile nel cespuglio da lontano!
        }
        if (alpha > 0.15f) {
            for (size_t i = 0; i < f.trail.size(); i++) {
                float k = (float)(i + 1) / (float)f.trail.size();
                Color tc = f.def->color;
                int ts = f.def->trailStyle;
                if (ts == 1) tc = MixC({ 255, 60, 20, 255 }, { 255, 210, 40, 255 }, k);
                else if (ts == 2) tc = { 125, 225, 255, 255 };
                else if (ts == 3) tc = ColorFromHSV(fmodf(t * 140.0f + i * 38.0f, 360.0f), 0.85f, 1.0f);
                else if (ts == 4) tc = (i & 1) ? Color{ 56, 225, 255, 255 } : WHITE;
                else if (ts == 5) tc = { 145, 50, 235, 255 };
                DrawSphere({ f.trail[i].x, f.r * 0.7f, f.trail[i].y }, f.r * 0.35f * k, Alp(tc, 0.25f * k * alpha));
            }
            for (size_t k = 0; k < f.tail.size(); k += 2) {
                DrawSphere({ f.tail[k].x, f.r * 0.55f, f.tail[k].y }, f.r * 0.42f, Alp(f.def->color, alpha));
            }
            DrawBall3D(f.def, f.fusedDef, f.pos, f.r, f.angle, f.look, t, f.sqX, f.sqY, f.hitFlash, alpha);
            if (f.blades > 0) for (int bi = 0; bi < f.blades; bi++) {
                float a = f.angle + bi * (2 * PI / f.blades);
                DrawCube({ f.pos.x + cosf(a) * (f.r + 0.65f), f.r, f.pos.y + sinf(a) * (f.r + 0.65f) }, 0.4f, 0.14f, 0.22f, Alp({ 210, 240, 255, 255 }, alpha));
            }
            if (f.shield > 0) DrawSphereWires({ f.pos.x, f.r, f.pos.y }, f.r + 0.20f, 8, 12, Alp(Pal::Cyan, 0.55f * alpha));
        }
    }

    // Proiettili
    for (const auto& p : m.projectiles) DrawSphere({ p.pos.x, 0.55f, p.pos.y }, p.r, p.color);
    // Laser
    for (const auto& l : m.lasers) DrawLine3D({ l.p1.x, 0.6f, l.p1.y }, { l.p2.x, 0.6f, l.p2.y }, l.color);
    // Raggi continui
    for (const auto& cb : m.contBeams) if (cb.ownerIdx >= 0 && cb.ownerIdx < (int)m.fighters.size()) {
        const auto& ow = m.fighters[cb.ownerIdx];
        auto pts = m.ComputeBounceRay(ow.pos, cb.track ? ow.look : cb.spinAngle, cb.bounces);
        for (size_t s = 0; s + 1 < pts.size(); s++) DrawCylinderEx({ pts[s].x, 0.6f, pts[s].y }, { pts[s + 1].x, 0.6f, pts[s + 1].y }, 0.22f, 0.22f, 6, cb.color);
    }
    // Onde d'urto e particelle
    for (const auto& sw : m.shockwaves) DrawCircle3D({ sw.pos.x, 0.15f, sw.pos.y }, sw.r, { 1, 0, 0 }, 90.0f, Alp(sw.color, sw.life / std::max(0.01f, sw.maxLife)));
    for (const auto& pt : m.particles) DrawSphere({ pt.pos.x, pt.y, pt.pos.y }, pt.r, Alp(pt.color, pt.life / std::max(0.01f, pt.maxLife)));

    // Freccia mira
    if (aim) {
        for (int k = 1; k <= 6; k++) {
            Vector2 p = { aim->from.x + cosf(aim->angle) * k * 1.15f, aim->from.y + sinf(aim->angle) * k * 1.15f };
            DrawSphere({ p.x, 0.8f, p.y }, 0.18f, k == 6 ? Pal::Pink : Pal::Cyan);
        }
    }
    EndMode3D();
}

void RenderArenaOverlay(const ArenaMatch& m, const Camera3D& cam, const UI& ui) {
    for (const auto& h : m.hazards) {
        if (h.type == HazardType::DICE || h.type == HazardType::WDC_CELL) {
            Vector2 sp = GetWorldToScreen({ h.pos.x, 0.90f, h.pos.y }, cam);
            char nb[12]; std::snprintf(nb, sizeof(nb), "%d", h.val);
            ui.TextOut(nb, sp.x / ui.scale, sp.y / ui.scale, 22.0f, h.type == HazardType::WDC_CELL ? Pal::Gold : WHITE, 1.8f);
        }
    }
    for (const auto& bx : m.boxes) {
        if (bx.hp < bx.maxHp) {
            Vector2 sp = GetWorldToScreen({ bx.pos.x, 1.4f, bx.pos.y }, cam);
            float sx = sp.x / ui.scale, sy = sp.y / ui.scale;
            ui.Bar({ sx - 24, sy, 48, 6 }, (float)bx.hp / (float)bx.maxHp, Pal::Gold, { 20, 20, 20, 220 });
        }
    }
    for (const auto& f : m.fighters) {
        if (f.hp <= 0) continue;
        if (m.showdown && f.team != 0 && f.inBush && !m.fighters.empty()) {
            if (hypotf(f.pos.x - m.fighters[0].pos.x, f.pos.y - m.fighters[0].pos.y) > 4.2f) continue;
        }
        Vector2 sp = GetWorldToScreen({ f.pos.x, f.r * 2.15f + 0.35f, f.pos.y }, cam);
        float sx = sp.x / ui.scale, sy = sp.y / ui.scale;
        Color bc = (f.team == 0) ? Pal::Green : Pal::Red;
        ui.Bar({ sx - 28, sy - 6, 56, 8 }, (float)f.hp / (float)std::max(1, f.maxHp), bc, { 6, 10, 18, 225 });
        char hpTxt[24];
        if (f.cubes > 0) std::snprintf(hpTxt, sizeof(hpTxt), "%d [+%d]", f.hp, f.cubes);
        else std::snprintf(hpTxt, sizeof(hpTxt), "%d", f.hp);
        ui.TextOut(hpTxt, sx, sy - 16, 12.5f, f.cubes > 0 ? Pal::Green : WHITE, 1.2f);
    }
    for (const auto& ft : m.texts) {
        Vector2 sp = GetWorldToScreen({ ft.pos.x, ft.y, ft.pos.y }, cam);
        ui.TextOut(ft.text.c_str(), sp.x / ui.scale, sp.y / ui.scale, 15.0f, Alp(ft.color, std::min(1.0f, ft.life * 2.0f)), 1.4f);
    }
}