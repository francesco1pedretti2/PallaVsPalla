#include "game.hpp"
#include "local_llm.hpp"
#include "render.hpp"
#include "ui_helpers.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

void PallaGame::TopBar(const char*, bool) {
    DrawRectangle(0, 0, (int)std::ceil(W), 60, { 8, 12, 24, 232 }); DrawRectangle(0, 59, (int)std::ceil(W), 1, { 255, 255, 255, 26 });
    ui.Orb(34, 30, 15, Pal::Cyan);
    ui.Text("PALLA VS PALLA", 58, 12, 27, Pal::Text, true);
    float tw = ui.Measure("PALLA VS PALLA", 27, true).x; ui.Pill({ 58 + tw + 10, 19, 42, 23 }, "3D", Pal::Cyan, { 8, 22, 34, 255 }, 13);
    if (ui.Button({ W - 124.0f, 10, 110, 40 }, soundOn ? "Audio ON" : "Audio OFF", Pal::PanelHi, Pal::Text, 15)) { soundOn = !soundOn; WriteSettings(); SND(SFX_CLICK); }
    float lx = W - 124.0f - 14.0f - 170.0f;
    if (ui.Button({ lx - 124.0f, 10, 110, 40 }, "Opzioni", Pal::PanelHi, Pal::Gold, 15)) Go(GameState::SETTINGS);
    ui.Panel({ lx, 12, 170, 36 }, 12, { 16, 22, 40, 235 }, Pal::Border, 1.2f, false);
    char lv[24]; std::snprintf(lv, sizeof(lv), "LV %d", save.level); ui.Text(lv, lx + 12, 18, 16, Pal::Gold, true);
    ui.Bar({ lx + 62, 25, 96, 10 }, (float)save.xp / (float)std::max(1, save.level * 100), Pal::Gold, { 40, 48, 72, 255 });
}

void PallaGame::Rail() {
    Rectangle r = { 14, 74, 204, H - 88 }; ui.Panel(r, 18, { 12, 18, 34, 232 }, Pal::Border, 1.2f);
    bool inLobby = state == GameState::LOBBY, inPick = state == GameState::COLLECTION && collPick, inList = state == GameState::COLLECTION && !collPick;
    if (ui.Button({ 24, 86, 184, 50 }, "BATTAGLIA", inLobby ? Pal::Blue : Pal::PanelHi, Pal::Text, 17)) { if (!inLobby) { collPick = false; Go(GameState::LOBBY); } }
    char nb[40]; int live = 0; for (const auto& b : GetBallCatalog()) if (!b.deleted) live++; std::snprintf(nb, sizeof(nb), "PALLE (%d)", live);
    if (ui.Button({ 24, 144, 184, 50 }, nb, inList ? Pal::Blue : Pal::PanelHi, Pal::Text, 17)) { if (!inList) { collPick = false; Go(GameState::COLLECTION); collScroll = 0; } }
    if (ui.Button({ 24, 202, 184, 50 }, "CAMPO DI PROVA", inPick ? Pal::Blue : Pal::PanelHi, inPick ? Pal::Text : Pal::Green, 15.5f)) { if (!inPick) { collPick = true; Go(GameState::COLLECTION); collScroll = 0; } }
    if (ui.Button({ 24, 260, 184, 50 }, "CLASSIFICA", state == GameState::TIER ? Pal::Blue : Pal::PanelHi, state == GameState::TIER ? Pal::Text : Pal::Gold, 17)) { if (state != GameState::TIER) { collPick = false; Go(GameState::TIER); } }
    Rectangle p = { 24, r.y + r.height - 150, 184, 138 }; ui.Panel(p, 14, { 20, 28, 50, 255 }, { 60, 78, 120, 120 }, 1.0f, false);
    ui.Text("PROFILO", p.x + 14, p.y + 10, 13, Pal::Muted, true);
    char b[48];
    std::snprintf(b, sizeof(b), "Vittorie  %d", save.wins); ui.Text(b, p.x + 14, p.y + 34, 16, Pal::Text);
    std::snprintf(b, sizeof(b), "Serie  %d", save.streak); ui.Text(b, p.x + 14, p.y + 62, 16, Pal::Text);
    std::snprintf(b, sizeof(b), "Punti RP  %d", save.rp); ui.Text(b, p.x + 14, p.y + 90, 16, Pal::Gold, true);
}

void PallaGame::Toast() {
    if (toastTimer <= 0.0f || toastMsg.empty()) return;
    float a = Clamp01(toastTimer * 2.0f); Vector2 m = ui.Measure(toastMsg.c_str(), 16, true); float w = std::min(W - 40.0f, m.x + 44.0f);
    Rectangle r = { W * 0.5f - w * 0.5f, H - 78.0f - (1.0f - a) * 10.0f, w, 44 };
    ui.Panel(r, 22, A({ 18, 26, 48, 255 }, a), A(Pal::Cyan, a * 0.8f), 1.5f, false);
    ui.TextC(ui.Fit(toastMsg, w - 30, 16, true).c_str(), r.x + w * 0.5f, r.y + 22, 16, A(Pal::Text, a), true);
}

void PallaGame::Hearts(float x, float y, int n, bool right) {
    for (int i = 0; i < 3; i++) { float cx = right ? x - 10 - i * 28.0f : x + 10 + i * 28.0f; ui.Heart(cx, y, 9.5f, i < n ? Pal::Red : Color{ 52, 60, 88, 255 }); }
}

void PallaGame::Hud() {
    Rectangle l = { 14, 12, 238, 56 }; ui.Panel(l, 16, { 10, 16, 32, 218 }, A(Pal::Green, 0.55f), 1.5f);
    ui.Text("TU", l.x + 16, l.y + 8, 13, Pal::Green, true);
    if (selectedPrimary) ui.TextR(ui.Fit(selectedPrimary->name, 150, 14).c_str(), l.x + l.width - 14, l.y + 8, 14, Pal::Muted);
    Hearts(l.x + 18, l.y + 38, allyHearts, false);
    Rectangle rr = { W - 252.0f, 12, 238, 56 }; ui.Panel(rr, 16, { 10, 16, 32, 218 }, A(Pal::Red, 0.55f), 1.5f);
    ui.TextR("NEMICO", rr.x + rr.width - 16, rr.y + 8, 13, Pal::Red, true);
    if (!roundEnemies.empty() && roundEnemies[0].first) ui.Text(ui.Fit(roundEnemies[0].first->name, 150, 14).c_str(), rr.x + 14, rr.y + 8, 14, Pal::Muted);
    Hearts(rr.x + rr.width - 18, rr.y + 38, enemyHearts, true);
    char rb[24]; std::snprintf(rb, sizeof(rb), "ROUND %d", roundNum);
    ui.Panel({ W * 0.5f - 85, 12, 170, 40 }, 20, { 10, 16, 32, 218 }, Pal::Border, 1.2f);
    ui.TextC(rb, W * 0.5f, 32, 18, Pal::Text, true);
}

void PallaGame::StatBars(const BallDef* d, Rectangle r) {
    struct Row { const char* n; float v, mx; Color c; char t[16]; } rows[3] = {
        { "HP", (float)d->hp, 200.0f, Pal::Red, "" }, { "DANNO", (float)d->dmg, 40.0f, Pal::Orange, "" }, { "VELOCITÀ", d->speedMult, 2.0f, Pal::Cyan, "" } };
    std::snprintf(rows[0].t, 16, "%d", d->hp); std::snprintf(rows[1].t, 16, "%d", d->dmg); std::snprintf(rows[2].t, 16, "%.2f", d->speedMult);
    for (int i = 0; i < 3; i++) {
        float y = r.y + i * (r.height / 3.0f);
        ui.Text(rows[i].n, r.x, y, 12.5f, Pal::Muted, true); ui.TextR(rows[i].t, r.x + r.width, y - 1, 14, Pal::Text, true);
        ui.Bar({ r.x, y + 18, r.width, 8 }, rows[i].v / rows[i].mx, rows[i].c, { 36, 44, 70, 255 });
    }
}

int PallaGame::BallCard(const BallDef* def, Rectangle r, bool hl, bool showDesc, int buttons) {
    Color rc = RarityColor(def->rarity); bool held = ui.Held(r) && buttons == 0;
    Rectangle q = r; if (held) { q.y += 2; }
    ui.Panel(q, 16, held ? Color{ 28, 38, 66, 255 } : Color{ 20, 28, 50, 250 }, hl ? rc : A(rc, 0.55f), hl ? 3.0f : 1.6f);
    DrawRectangleRounded({ q.x + 3, q.y + 3, q.width - 6, std::min(96.0f, q.height * 0.42f) }, 0.25f, 10, A(rc, 0.16f));
    float s = std::min(q.width - 24.0f, std::min(120.0f, q.height * 0.46f)); Rectangle sp = { q.x + q.width * 0.5f - s * 0.5f, q.y + 6, s, s };
    const RenderTexture2D* rt = GetSprite(def);
    if (rt) DrawSprite(*rt, sp); else ui.Orb(sp.x + s * 0.5f, sp.y + s * 0.5f, s * 0.3f, def->color);
    const char* rn = RarityName(def->rarity); float pw = ui.Measure(rn, 11.5f, true).x + 18;
    ui.Pill({ q.x + 10, q.y + 10, pw, 20 }, rn, rc, (def->rarity == Rarity::Ultra || def->rarity == Rarity::Leggendario || def->rarity == Rarity::Raro) ? Color{ 12, 16, 28, 255 } : WHITE, 11.5f);
    if (def->isCustom) ui.Pill({ q.x + q.width - 40, q.y + 10, 30, 20 }, "AI", Pal::Cyan, { 8, 22, 34, 255 }, 11.5f);
    float ny = q.y + 6 + s + 6;
    ui.TextC(ui.Fit(def->name, q.width - 20, 18, true).c_str(), q.x + q.width * 0.5f, ny + 9, 18, Pal::Text, true);
    char st[48]; std::snprintf(st, sizeof(st), "HP %d    DMG %d", def->hp, def->dmg);
    ui.TextC(st, q.x + q.width * 0.5f, ny + 32, 14, { 150, 190, 240, 255 }, true);
    auto bIt = ballStats.find(def->id);
    if (bIt != ballStats.end() && (bIt->second.wins + bIt->second.losses) > 0) {
        char bs[24]; std::snprintf(bs, sizeof(bs), "%dV-%dS", bIt->second.wins, bIt->second.losses);
        ui.Pill({ q.x + q.width - 60, q.y + 34, 50, 17 }, bs, { 26, 40, 68, 220 }, Pal::Gold, 10.5f);
    }
    float bottom = q.y + q.height - (buttons ? 46.0f : 10.0f);
    if (showDesc && bottom - (ny + 48) > 16) ui.Wrap(def->desc, q.x + 14, ny + 50, q.width - 28, 12.5f, Pal::Muted, true, false, std::max(1, (int)((bottom - ny - 50) / 16.0f)));
    int res = 0;
    if (buttons == 1) {
        float bw = (q.width - 24 - 8) / 2.0f;
        if (ui.Button({ q.x + 12, q.y + q.height - 40, bw, 30 }, "PROVA", { 26, 110, 78, 255 }, WHITE, 13.5f)) res = 2;
        if (ui.Button({ q.x + 12 + bw + 8, q.y + q.height - 40, bw, 30 }, "MODIFICA", Pal::PanelHi, Pal::Cyan, 13.5f)) res = 1;
    } else if (buttons == 2) {
        if (ui.Button({ q.x + 12, q.y + q.height - 40, q.width - 24, 30 }, "PROVA CON QUESTA", { 26, 110, 78, 255 }, WHITE, 13.5f)) res = 2;
    }
    return res;
}

void PallaGame::ScreenLobby() {
    DrawRectangleGradientH(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 5, 8, 18, 238 }, { 5, 8, 18, 120 });
    TopBar("", true); Rail();
    float cx = 236, cw = W - cx - 16;
    ui.Text("MODALITÀ DI GIOCO", cx, 68, 22, Pal::Text, true);
    ui.Text("9 modalità tra cui Sopravvivenza, Boss Titano, Brawl Arena e Bluetooth PvP.", cx, 94, 13.5f, Pal::Muted);
    float gap = 10, mw = (cw - gap * 2) / 3.0f, mh = 92, top = 118;
    for (int i = 0; i < 9; i++) {
        Rectangle r = { cx + (i % 3) * (mw + gap), top + (i / 3) * (mh + gap), mw, mh }; Color ac = ModeAccent(i); bool sel = ((int)mode == i), held = ui.Held(r);
        Rectangle q = r; if (held) q.y += 2;
        ui.Panel(q, 14, sel ? Mix({ 18, 26, 48, 250 }, ac, 0.18f) : Color{ 16, 23, 42, 238 }, sel ? ac : Pal::Border, sel ? 2.8f : 1.2f);
        DrawRectangleRounded({ q.x + 10, q.y + 10, 4, q.height - 20 }, 1.0f, 6, ac);
        Vector2 gm = ui.Measure(kModeTag[i], 28, true); ui.Text(kModeTag[i], q.x + q.width - gm.x - 12, q.y + 6, 28, A(ac, sel ? 0.34f : 0.16f), true);
        ui.Text(kModeName[i], q.x + 22, q.y + 10, 17, Pal::Text, true);
        ui.Wrap(kModeDesc[i], q.x + 22, q.y + 34, q.width - 34, 12.5f, Pal::Muted, true, false, 2);
        if (sel) ui.Pill({ q.x + 22, q.y + q.height - 23, 86, 17 }, "ATTIVA", ac, { 10, 14, 26, 255 }, 10.5f);
        if (ui.Click(r)) { mode = (GameMode)i; btActive = false; twoPlayer = false; SND(SFX_CLICK); }
    }
    float my = top + (mh + gap) * 3 + 4;
    if (ui.Button({ cx, my, cw, 34 }, (std::string("Mutatore: ") + kMutName[mutator] + "  (" + kMutTip[mutator] + ")").c_str(), mutator ? Color{ 44, 34, 72, 245 } : Pal::PanelHi, mutator ? Pal::Gold : Pal::Muted, 13.5f)) { mutator = (mutator + 1) % 8; SND(SFX_CLICK); }
    float py = my + 44, bw = (cw - 24) / 3.0f;
    if (ui.Button({ cx, py, bw * 1.4f, 68 }, "GIOCA", Pal::Green, { 6, 30, 18, 255 }, 30)) { btActive = false; twoPlayer = false; StartNewMatch(); }
    if (ui.Button({ cx + bw * 1.4f + 12, py, bw * 0.8f - 6, 68 }, "2 GIOCATORI", Pal::PanelHi, Pal::Gold, 16)) StartTwoPlayer();
    if (ui.Button({ cx + bw * 2.2f + 18, py, bw * 0.8f - 6, 68 }, "BLUETOOTH PvP", Pal::Blue, WHITE, 16)) { btOpen = true; NativeBtInit(); btPaired.clear(); SND(SFX_CLICK); }
}

void PallaGame::ScreenCollection() {
    DrawRectangleGradientH(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 5, 8, 18, 150 }, { 5, 8, 18, 60 });
    TopBar("", true); Rail();
    float cx = 236, cw = W - cx - 16;
    if (collPick) { ui.Text("CAMPO DI PROVA", cx, 74, 24, Pal::Green, true); ui.Text("Scegli la palla da testare.", cx + 250, 82, 14, Pal::Muted); }
    else { ui.Text("ELENCO PALLE", cx, 74, 24, Pal::Text, true); char cnt[40]; int live2 = 0; for (const auto& b : GetBallCatalog()) if (!b.deleted) live2++; std::snprintf(cnt, sizeof(cnt), "%d palle", live2); ui.Text(cnt, cx + 190, 82, 14, Pal::Muted); }
    const char* names[7] = { "TUTTE", RarityName(Rarity::Raro), RarityName(Rarity::SuperRaro), RarityName(Rarity::Epico), RarityName(Rarity::Mitico), RarityName(Rarity::Leggendario), RarityName(Rarity::Ultra) };
    float fx = cx, fy = 106;
    for (int i = 0; i < 7; i++) {
        float w = ui.Measure(names[i], 12.5f, true).x + 22; Color c = (i == 0) ? Pal::Cyan : RarityColor((Rarity)(i - 1));
        if (ui.Chip({ fx, fy, w, 28 }, names[i], c, rarFilter == i - 1, 12.5f)) { rarFilter = i - 1; collScroll = 0; SND(SFX_CLICK); }
        fx += w + 6;
    }
    if (ui.Chip({ fx, fy, 88, 28 }, "Solo mie", Pal::Purple, collMineOnly, 12.5f)) { collMineOnly = !collMineOnly; collScroll = 0; SND(SFX_CLICK); }
    Rectangle sr = { cx + cw - 336, 70, 210, 30 };
    ui.Panel(sr, 10, { 16, 22, 42, 255 }, collFocus == 1 ? Pal::Cyan : Pal::Border, 1.3f, false);
    if (collSearch.empty()) ui.Text("Cerca palla...", sr.x + 10, sr.y + 6, 14, Pal::Dim);
    else ui.Text(ui.Fit(collSearch, sr.width - 36, 14).c_str(), sr.x + 10, sr.y + 6, 14, Pal::Text);
    if (ui.Click(sr)) {
#ifdef __ANDROID__
        nativeTarget = 7; OpenNativeInputDialog("Cerca palla per nome", collSearch);
#else
        collFocus = 1;
#endif
    }
    if (!collSearch.empty() && ui.Button({ sr.x + sr.width - 26, sr.y + 3, 22, 24 }, "X", Pal::PanelHi, Pal::Red, 12)) { collSearch.clear(); collScroll = 0; }
    if (!collPick && ui.Button({ cx + cw - 118, 70, 118, 30 }, "Importa palla", Pal::PanelHi, Pal::Cyan, 13.5f)) { if (ImportBall()) collScroll = 1e6f; }
    Rectangle area = { cx, 144, cw, H - 144 - 10 };
    int cols = std::max(2, (int)((cw + 14) / 214.0f)); float gap = 14, cwid = (cw - gap * (cols - 1)) / cols, ch = 268;
    std::string qLow = collSearch; for (char& c : qLow) c = (char)std::tolower((unsigned char)c);
    std::vector<const BallDef*> items;
    for (const auto& b : GetBallCatalog()) {
        if (b.deleted) continue;
        if (rarFilter >= 0 && (int)b.rarity != rarFilter) continue;
        if (collMineOnly && !b.isCustom && !editedIds.count(b.id)) continue;
        if (!qLow.empty()) {
            std::string nl = b.name; for (char& c : nl) c = (char)std::tolower((unsigned char)c);
            std::string dl = b.desc; for (char& c : dl) c = (char)std::tolower((unsigned char)c);
            if (nl.find(qLow) == std::string::npos && dl.find(qLow) == std::string::npos) continue;
        }
        items.push_back(&b);
    }
    int off = collPick ? 0 : 2; int total = (int)items.size() + off; int rows = (total + cols - 1) / cols; float contentH = rows * (ch + gap) + 8, maxScroll = std::max(0.0f, contentH - area.height);
    const InputState& in = ui.in;
    if (ui.enabled && ui.Inside(area, in.pos)) collScroll -= in.wheel * 60.0f;
    if (ui.enabled && in.down && ui.Inside(area, in.pressPos)) collScroll -= in.dragDy;
    collScroll = std::max(0.0f, std::min(maxScroll, collScroll));
    ui.ScissorBegin(area);
    for (int i = 0; i < total; i++) {
        Rectangle r = { area.x + (i % cols) * (cwid + gap), area.y + (i / cols) * (ch + gap) - collScroll + 4, cwid, ch };
        if (r.y > area.y + area.height || r.y + r.height < area.y) continue;
        bool visible = ui.Inside(area, in.pos);
        if (i == 0 && !collPick) {
            bool held = ui.Held(r) && visible; Rectangle q = r; if (held) q.y += 2;
            ui.Panel(q, 16, { 14, 26, 46, 250 }, A(Pal::Cyan, 0.8f), 2.2f);
            DrawRectangleRounded({ q.x + 3, q.y + 3, q.width - 6, 100 }, 0.25f, 10, A(Pal::Cyan, 0.12f));
            float px = q.x + q.width * 0.5f, py = q.y + 74; DrawCircleV({ px, py }, 38, A(Pal::Cyan, 0.18f));
            DrawRectangleRounded({ px - 3.5f, py - 20, 7, 40 }, 1.0f, 6, Pal::Cyan); DrawRectangleRounded({ px - 20, py - 3.5f, 40, 7 }, 1.0f, 6, Pal::Cyan);
            ui.TextC("CREA CON AI", px, q.y + 148, 19, Pal::Text, true);
            ui.Wrap("Usa l'AI Locale 0ms, Qwen 0.5B o Gemini Online.", q.x + 16, q.y + 172, q.width - 32, 13, Pal::Muted, true, false, 3);
            if (ui.Click(r) && visible) { OpenAiChatStudio(); break; }
        } else if (i == 1 && !collPick) {
            bool held = ui.Held(r) && visible; Rectangle q = r; if (held) q.y += 2;
            ui.Panel(q, 16, { 16, 30, 42, 250 }, A(Pal::Green, 0.85f), 2.2f);
            DrawRectangleRounded({ q.x + 3, q.y + 3, q.width - 6, 100 }, 0.25f, 10, A(Pal::Green, 0.12f));
            float px = q.x + q.width * 0.5f, py = q.y + 74; DrawCircleV({ px, py }, 38, A(Pal::Green, 0.18f));
            DrawRectangleRounded({ px - 18, py - 18, 36, 36 }, 0.25f, 6, Pal::Green); DrawRectangleRounded({ px - 10, py - 10, 20, 20 }, 0.25f, 4, { 16, 30, 42, 255 });
            ui.TextC("CREA SENZA AI", px, q.y + 148, 19, Pal::Text, true);
            ui.Wrap("Editor libero: statistiche, 42 abilità speciali, motivi 3D e Python.", q.x + 16, q.y + 172, q.width - 32, 13, Pal::Muted, true, false, 3);
            if (ui.Click(r) && visible) { OpenEditorForNew(); break; }
        } else {
            const BallDef* d = items[i - off];
            int act = BallCard(d, r, false, true, collPick ? 2 : 1);
            if (act && visible) { if (act == 1) OpenEditor(const_cast<BallDef*>(d)); else StartTraining(*d, GameState::COLLECTION); break; }
        }
    }
    ui.ScissorEnd();
    if (collScroll > 1e5f) collScroll = maxScroll;
}

void PallaGame::ScreenAiChat() {
    aiUnseen = false;
    DrawRectangle(0, 0, (int)std::ceil(W), 58, { 8, 12, 24, 235 }); DrawRectangle(0, 57, (int)std::ceil(W), 1, { 255, 255, 255, 26 });
    if (ui.Button({ 14, 9, 118, 40 }, "Indietro", Pal::PanelHi, Pal::Text, 16)) { if (aiEditMode) state = GameState::EDIT; else Go(GameState::COLLECTION); return; }
    ui.Text("AI STUDIO", 148, 9, 26, Pal::Text, true);
    ui.Text(aiMode == 2 ? "AI Locale Istantanea (0 ms, offline)" : (aiMode == 3 ? (LocalLlmHasModelFile() ? "LLM Qwen2.5-0.5B Offline (-O3)" : "AI Locale") : (AiGetModel().empty() ? "creatore di palle con Gemini" : ("Gemini  -  " + AiGetModel()).c_str())), 150, 36, 12.5f, aiMode >= 2 ? Pal::Green : Pal::Muted);
    bool hasKey = !geminiApiKey.empty();
    if (ui.Button({ W - 354.0f, 9, 196, 40 }, hasKey ? "API Key: OK (cambia)" : "IMPOSTA API KEY", hasKey ? Color{ 28, 92, 62, 255 } : Pal::Orange, hasKey ? Pal::Text : Color{ 40, 20, 4, 255 }, 15)) { keyModal = true; modalKey = geminiApiKey; modalError.clear(); modalOffer = false; }
    if (ui.Button({ W - 150.0f, 9, 136, 40 }, "Ottieni key", Pal::Blue, WHITE, 15)) OpenURL("https://aistudio.google.com/apikey");
    { static const char* modeNm[4] = { "Modo: Gemini Lite", "Modo: Gemini Flash", "Modo: Locale 0ms", "Modo: Qwen 0.5B" };
      static const char* modeTip[4] = { "Gemini 3.5 Flash Lite", "Gemini 3.8 / 3.7 Flash", "Locale (0ms): crea subito senza internet!", "Qwen 0.5B (GGUF): modello neurale offline" };
      if (ui.Chip({ W - 498.0f, 14, 132, 30 }, modeNm[aiMode % 4], aiMode >= 2 ? Pal::Green : Pal::Gold, true, 12.5f)) { aiMode = (aiMode + 1) % 4; AiSetMode(aiMode); WriteKey(); SetToast(modeTip[aiMode]); }
      if (ui.Chip({ W - 608.0f, 14, 100, 30 }, "Test rete", Pal::Cyan, false, 13.0f)) { diagOpen = true; StartDiag(); } }

    float rw = 340, gap = 14; Rectangle chat = { 14, 68, W - 28 - rw - gap, H - 80 }, side = { W - 14 - rw, 68, rw, H - 80 };
    ui.Panel(chat, 18, { 12, 18, 34, 236 }, Pal::Border, 1.2f);
    Rectangle inp = { chat.x + 12, chat.y + chat.height - 12 - 50, chat.width - 24 - 112, 50 }, sendR = { inp.x + inp.width + 10, inp.y, 102, 50 };
    bool busy = AiBusyHere();
    ui.Panel(inp, 14, { 22, 30, 54, 255 }, ui.Held(inp) ? Pal::Cyan : Pal::Border, 1.5f, false);
    std::string shownIn = ui.Fit(chatInput, inp.width - 28, 17);
    if (chatInput.empty()) ui.Text("Descrivi cosa deve fare la palla...", inp.x + 14, inp.y + 14, 17, Pal::Dim);
    else ui.Text(shownIn.c_str(), inp.x + 14, inp.y + 14, 17, Pal::Text);
    if (ui.Click(inp) && !busy) { nativeTarget = 1; OpenNativeInputDialog("Cosa deve fare la palla?", chatInput); }
    if (busy) { if (ui.Button(sendR, "STOP", { 170, 40, 60, 255 }, WHITE, 18)) AiCancel(); }
    else if (ui.Button(sendR, "INVIA", Pal::Cyan, { 6, 24, 34, 255 }, 18, chatInput.empty())) SendAiChatMessage();

    float chipsY = inp.y - 10 - 30, chipX = chat.x + 12;
    static const char* chipLabel[4] = { "Buco nero", "Pioggia meteore", "Fulmine a catena", "Ferma il tempo" };
    static const char* chipText[4] = { "Una palla che apre un buco nero sul nemico ogni 6 secondi", "Una palla fiamma che fa cadere una pioggia di meteore",
                                       "Una palla elettrica con fulmini a catena e stordimento", "Una palla crono che ferma il tempo sotto il 50% di vita" };
    for (int i = 0; i < 4; i++) {
        float w = ui.Measure(chipLabel[i], 13, true).x + 26; if (chipX + w > chat.x + chat.width - 12) break;
        if (ui.Chip({ chipX, chipsY, w, 30 }, chipLabel[i], ModeAccent(i), false, 13) && !busy) { chatInput = chipText[i]; SendAiChatMessage(); }
        chipX += w + 8;
    }

    Rectangle area = { chat.x + 12, chat.y + 12, chat.width - 24, chipsY - 10 - (chat.y + 12) };
    float maxBW = area.width * 0.82f, fs = 15.5f, pad = 12; float total = 0;
    struct Item { const ChatTurn* t; std::string txt; float h; }; std::vector<Item> items;
    for (const auto& t : chatHistory) { Item it; it.t = &t; it.txt = t.shown.empty() ? t.text : t.shown; it.h = ui.Wrap(it.txt, 0, 0, maxBW - pad * 2, fs, WHITE, false) + pad * 2; total += it.h + 10; items.push_back(it); }
    float liveH = 38.0f; if (busy && !liveChat.empty()) liveH = ui.Wrap(liveChat, 0, 0, maxBW - pad * 2, fs, WHITE, false) + pad * 2 + 22;
    if (busy) total += liveH + 8;
    float maxScroll = std::max(0.0f, total - area.height); const InputState& in = ui.in;
    if (ui.enabled && ui.Inside(area, in.pos) && in.wheel != 0.0f) { chatScroll -= in.wheel * 50.0f; chatStick = false; }
    if (ui.enabled && in.down && ui.Inside(area, in.pressPos) && std::fabs(in.dragDy) > 0.0f) { chatScroll -= in.dragDy; chatStick = false; }
    if (chatStick) chatScroll = maxScroll;
    chatScroll = std::max(0.0f, std::min(maxScroll, chatScroll)); if (chatScroll >= maxScroll - 1.0f) chatStick = true;
    ui.ScissorBegin(area);
    float y = area.y - chatScroll;
    for (const auto& it : items) {
        bool user = it.t->isUser, err = it.t->isError; float bw = std::min(maxBW, ui.Measure(it.txt.c_str(), fs).x + pad * 2 + 4);
        if (it.h > pad * 2 + fs * 1.3f) bw = maxBW;
        Rectangle b = { user ? area.x + area.width - bw : area.x, y, bw, it.h };
        if (b.y + b.height >= area.y && b.y <= area.y + area.height) {
            Color fill = user ? Color{ 37, 99, 235, 255 } : (err ? Color{ 70, 24, 36, 255 } : Color{ 28, 38, 66, 255 });
            ui.Panel(b, 16, fill, user ? Color{ 90, 150, 255, 255 } : (err ? Pal::Red : Pal::Border), 1.2f, false);
            ui.Wrap(it.txt, b.x + pad, b.y + pad, bw - pad * 2, fs, err ? Color{ 255, 190, 200, 255 } : Pal::Text, true);
        }
        y += it.h + 10;
    }
    if (busy) {
        bool hasText = !liveChat.empty(); float bw = hasText ? maxBW : 250.0f; Rectangle b = { area.x, y, bw, liveH }; ui.Panel(b, 16, { 28, 38, 66, 255 }, A(Pal::Cyan, 0.5f), 1.2f, false);
        char tb[48]; std::snprintf(tb, sizeof(tb), hasText ? "AI scrive... %ds" : "AI sta pensando... %ds", (int)aiBusyTime); ui.Text(tb, b.x + 20, b.y + 10, 14, Pal::Muted);
        if (hasText) ui.Wrap(liveChat, b.x + pad, b.y + 32, bw - pad * 2, fs, Pal::Text, true);
    }
    ui.ScissorEnd();

    ui.Panel(side, 18, { 12, 18, 34, 236 }, Pal::Border, 1.2f);
    const BallDef& sd = (busy && liveActive) ? liveDraft : draftCustom;
    Rectangle pv = { side.x + 10, side.y + 10, side.width - 20, (side.width - 20) * 0.75f };
    DrawRectangleRounded(pv, 0.07f, 10, { 14, 20, 38, 255 }); DrawSprite(previewTex, pv); DrawRectangleRoundedLinesEx(pv, 0.07f, 10, 1.5f, A(RarityColor(sd.rarity), 0.8f));
    float y2 = pv.y + pv.height + 14; bool has = !sd.scriptRules.empty();
    ui.TextC(ui.Fit(sd.name, side.width - 30, 21, true).c_str(), side.x + side.width * 0.5f, y2 + 10, 21, Pal::Text, true);
    const char* rn = RarityName(sd.rarity); float pw = ui.Measure(rn, 12, true).x + 22;
    ui.Pill({ side.x + side.width * 0.5f - pw * 0.5f, y2 + 28, pw, 21 }, rn, RarityColor(sd.rarity), { 12, 16, 28, 255 }, 12);
    StatBars(&sd, { side.x + 18, y2 + 62, side.width - 36, 96 });
    float dy = y2 + 168;
    if (has) { char rc[32]; std::snprintf(rc, sizeof(rc), "%d regole attive", (int)sd.scriptRules.size()); ui.Text(rc, side.x + 18, dy, 12.5f, Pal::Cyan, true); }
    int nb = aiEditMode ? 3 : 2; float bh = 46.0f, bg = 8.0f, btop = side.y + side.height - 12 - nb * bh - (nb - 1) * bg;
    ui.Wrap(busy ? (liveChat.empty() ? std::string("AI sta componendo la palla...") : liveChat) : (has ? draftCustom.desc : "Scrivi cosa deve fare la tua palla."), side.x + 18, dy + (has ? 20 : 0), side.width - 36, 13, Pal::Muted, true, false, std::max(2, (int)((btop - 8 - dy - 22) / 17.0f)));
    auto bt = [&](int i) { return Rectangle{ side.x + 14, btop + i * (bh + bg), side.width - 28, bh }; };
    if (ui.Button(bt(0), "PROVA (campo di prova)", { 26, 110, 78, 255 }, WHITE, 16, !has || busy)) { StartTraining(draftCustom, GameState::AI_CHAT); return; }
    if (aiEditMode) {
        if (ui.Button(bt(1), "APPLICA ALL'EDITOR", Pal::Blue, WHITE, 16, !has || busy)) { ApplyAiDraftToEditor(); return; }
        if (ui.Button(bt(2), "APPLICA E SALVA", Pal::Green, { 6, 30, 18, 255 }, 16, !has || busy)) { ApplyAiDraftToEditor(); SaveEdit(); return; }
    } else {
        if (ui.Button(bt(1), "SALVA NELL'ELENCO", Pal::Green, { 6, 30, 18, 255 }, 16, !has || busy)) { SaveCustomBall(false); return; }
    }
}

static void RpsIcon(int kind, float cx, float cy, float s, Color c) {
    if (kind == 0) {
        DrawCircleV({ cx, cy + s * 0.06f }, s * 0.42f, Lighten(c, 0.55f)); DrawCircleV({ cx - s * 0.04f, cy }, s * 0.40f, c);
        DrawCircleV({ cx - s * 0.16f, cy - s * 0.14f }, s * 0.11f, { 255, 255, 255, 70 });
    } else if (kind == 1) {
        Rectangle p = { cx - s * 0.30f, cy - s * 0.40f, s * 0.60f, s * 0.80f };
        DrawRectangleRounded({ p.x, p.y + 3, p.width, p.height }, 0.14f, 8, Lighten(c, 0.55f)); DrawRectangleRounded(p, 0.14f, 8, c);
    } else {
        DrawLineEx({ cx - s * 0.30f, cy + s * 0.34f }, { cx + s * 0.22f, cy - s * 0.38f }, s * 0.10f, c);
        DrawLineEx({ cx + s * 0.30f, cy + s * 0.34f }, { cx - s * 0.22f, cy - s * 0.38f }, s * 0.10f, Lighten(c, 0.85f));
    }
}

void PallaGame::ScreenRps() {
    static const char* names[3] = { "SASSO", "CARTA", "FORBICE" }; const Color cols[3] = { { 156, 163, 175, 255 }, { 240, 244, 250, 255 }, { 251, 113, 133, 255 } };
    ui.TextC("SASSO CARTA FORBICE", W * 0.5f, 86, 36, Pal::Text, true);
    ui.TextC("Chi vince parte con +25 HP e +2 danno nel primo round!", W * 0.5f, 126, 17, Pal::Muted, false);
    float rw = 230, gap = 22, sx = W * 0.5f - (rw * 3 + gap * 2) * 0.5f, y = 190;
    if (rpsPlayer < 0) {
        for (int i = 0; i < 3; i++) {
            Rectangle r = { sx + i * (rw + gap), y, rw, 190 }; bool held = ui.Held(r); Rectangle q = r; if (held) q.y += 2;
            ui.Panel(q, 20, { 18, 26, 48, 245 }, held ? Pal::Pink : Pal::Border, held ? 3.0f : 1.5f);
            RpsIcon(i, q.x + rw * 0.5f, q.y + 84, 110, cols[i]); ui.TextC(names[i], q.x + rw * 0.5f, q.y + 160, 20, Pal::Text, true);
            if (ui.Click(r)) {
                rpsPlayer = i; rpsEnemy = rand() % 3;
                rpsOutcome = (rpsPlayer == rpsEnemy) ? 0 : (((rpsPlayer == 0 && rpsEnemy == 2) || (rpsPlayer == 1 && rpsEnemy == 0) || (rpsPlayer == 2 && rpsEnemy == 1)) ? 1 : -1);
                rpsShowTimer = 0.55f; SND(rpsOutcome == 1 ? SFX_WIN : SFX_CLICK);
            }
        }
    } else {
        float k = Clamp01((0.55f - rpsShowTimer) * 4.0f);
        ui.Panel({ W * 0.5f - 300, 180, 600, 230 }, 24, { 16, 23, 42, 250 }, rpsOutcome == 1 ? Pal::Green : (rpsOutcome < 0 ? Pal::Red : Pal::Border), 2.5f);
        ui.TextC("TU", W * 0.5f - 160, 205, 16, Pal::Green, true); ui.TextC("NEMICO", W * 0.5f + 160, 205, 16, Pal::Red, true);
        RpsIcon(rpsPlayer, W * 0.5f - 160, 290, 120 * (0.6f + 0.4f * k), cols[rpsPlayer]); RpsIcon(rpsEnemy, W * 0.5f + 160, 290, 120 * (0.6f + 0.4f * k), cols[rpsEnemy]);
        ui.TextC("VS", W * 0.5f, 290, 30, Pal::Muted, true);
        ui.TextC(rpsOutcome == 1 ? "VINTO! +25 HP  +2 DANNO" : (rpsOutcome < 0 ? "PERSO" : "PAREGGIO"), W * 0.5f, 376, 26, rpsOutcome == 1 ? Pal::Green : (rpsOutcome < 0 ? Pal::Red : Pal::Muted), true);
    }
    if (rpsPlayer < 0 && ui.Button({ W * 0.5f - 90, y + 224, 180, 48 }, "Lobby", Pal::PanelHi, Pal::Text, 16)) Go(GameState::LOBBY);
}

void PallaGame::ScreenDraft() {
    char hdr[96];
    if (btActive) std::snprintf(hdr, sizeof(hdr), "BLUETOOTH PvP  -  SCEGLI LA TUA PALLA");
    else if (twoPlayer) std::snprintf(hdr, sizeof(hdr), "2 GIOCATORI  -  TOCCA AL GIOCATORE %d", pickingP2 ? 2 : 1);
    else if (mode == GameMode::MODE_FUSION) std::snprintf(hdr, sizeof(hdr), "ROUND %d  -  SCEGLI %s (FUSIONE)", roundNum, pickingSecondFusion ? "LA 2ª PALLA" : "LA 1ª PALLA");
    else std::snprintf(hdr, sizeof(hdr), "ROUND %d  -  SCEGLI LA TUA PALLA", roundNum);
    Hud(); ui.TextC(hdr, W * 0.5f, 76, 24, Pal::Text, true);

    float cy = 100;
    if (!btActive && !twoPlayer && !roundEnemies.empty() && roundEnemies[0].first) {
        const BallDef* ed = roundEnemies[0].first;
        Rectangle ep = { W * 0.5f - 320, cy, 640, 86 };
        ui.Panel(ep, 14, { 26, 18, 32, 240 }, A(Pal::Red, 0.7f), 1.6f);
        const RenderTexture2D* ert = GetSprite(ed); Rectangle esp = { ep.x + 12, ep.y + 5, 76, 76 };
        if (ert) DrawSprite(*ert, esp); else ui.Orb(esp.x + 38, esp.y + 38, 22, ed->color);
        ui.Pill({ ep.x + 98, ep.y + 10, 96, 18 }, "AVVERSARIO", Pal::Red, WHITE, 10.5f);
        std::string ename = ed->name + (roundEnemies[0].second ? " + " + roundEnemies[0].second->name : "");
        ui.Text(ui.Fit(ename, 330, 18, true).c_str(), ep.x + 204, ep.y + 8, 18, Pal::Text, true);
        char est[48]; std::snprintf(est, sizeof(est), "HP %d  |  DMG %d  |  %s", ed->hp, ed->dmg, RarityName(ed->rarity));
        ui.Text(est, ep.x + 98, ep.y + 34, 13, { 255, 190, 200, 255 }, true);
        ui.Wrap(ed->desc, ep.x + 98, ep.y + 52, ep.width - 114, 12, Pal::Muted, true, false, 1);
        cy += 94;
    }

    auto pickBall = [&](const BallDef* b) {
        SND(SFX_CLICK);
        if (btActive) {
            selectedPrimary = b; NativeBtSend(std::string("BALL:") + b->id);
            if (btIsHost) btHostReady = true; else btClientReady = true;
            if (btHostReady && btClientReady) { p2Ball = FindBallById(btClientBallId); BeginAimPhase(); }
            else SetToast("In attesa dell'altro giocatore Bluetooth...");
            return;
        }
        if (twoPlayer && !pickingP2) { selectedPrimary = b; pickingP2 = true; RollDraftThree(); return; }
        if (twoPlayer && pickingP2) { p2Ball = b; BeginAimPhase(); return; }
        if (mode == GameMode::MODE_FUSION && !pickingSecondFusion) { selectedPrimary = b; pickingSecondFusion = true; RollDraftThree(); }
        else if (mode == GameMode::MODE_FUSION) { selectedSecondary = b; BeginAimPhase(); }
        else { selectedPrimary = b; BeginAimPhase(); }
    };

    if (opt.freePick || btActive) {
        Rectangle sr = { W * 0.5f - 280, cy, 340, 32 };
        ui.Panel(sr, 10, { 16, 22, 42, 255 }, collFocus == 1 ? Pal::Cyan : Pal::Border, 1.3f, false);
        if (collSearch.empty()) ui.Text("Cerca palla da usare...", sr.x + 12, sr.y + 7, 14, Pal::Dim);
        else ui.Text(ui.Fit(collSearch, sr.width - 36, 14).c_str(), sr.x + 12, sr.y + 7, 14, Pal::Text);
        if (ui.Click(sr)) {
#ifdef __ANDROID__
            nativeTarget = 7; OpenNativeInputDialog("Cerca palla", collSearch);
#else
            collFocus = 1;
#endif
        }
        if (ui.Button({ sr.x + sr.width + 12, cy, 208, 32 }, "Torna alla lobby", Pal::PanelHi, Pal::Text, 14)) Go(GameState::LOBBY);
        Rectangle area = { 24, cy + 40, W - 48, H - (cy + 48) };
        std::string ql = collSearch; for (char& c : ql) c = (char)std::tolower((unsigned char)c);
        std::vector<const BallDef*> list;
        for (const auto& b : GetBallCatalog()) if (!b.deleted) {
            std::string nl = b.name; for (char& c : nl) c = (char)std::tolower((unsigned char)c);
            if (ql.empty() || nl.find(ql) != std::string::npos) list.push_back(&b);
        }
        int cols = std::max(3, (int)((area.width + 12) / 210.0f)); float gap = 12, cw = (area.width - gap * (cols - 1)) / cols, ch = 205;
        int rows = ((int)list.size() + cols - 1) / cols; float maxS = std::max(0.0f, rows * (ch + gap) - area.height);
        const InputState& in = ui.in;
        if (ui.enabled && ui.Inside(area, in.pos)) collScroll -= in.wheel * 60.0f;
        if (ui.enabled && in.down && ui.Inside(area, in.pressPos)) collScroll -= in.dragDy;
        collScroll = std::max(0.0f, std::min(maxS, collScroll));
        ui.ScissorBegin(area);
        for (size_t i = 0; i < list.size(); i++) {
            Rectangle r = { area.x + (i % cols) * (cw + gap), area.y + (i / cols) * (ch + gap) - collScroll, cw, ch };
            if (r.y > area.y + area.height || r.y + r.height < area.y) continue;
            BallCard(list[i], r, ui.Held(r) && ui.Inside(area, in.pos), false);
            if (ui.Click(r) && ui.Inside(area, in.pos)) { pickBall(list[i]); break; }
        }
        ui.ScissorEnd();
        return;
    }

    float cw = std::min(290.0f, (W - 96) / 3.0f), gap = 18, sx = W * 0.5f - (cw * 3 + gap * 2) * 0.5f, ch = std::min(290.0f, H - cy - 86.0f);
    for (size_t i = 0; i < draftChoices.size(); i++) {
        Rectangle r = { sx + i * (cw + gap), cy, cw, ch }; BallCard(draftChoices[i], r, ui.Held(r), true);
        if (ui.Click(r)) { pickBall(draftChoices[i]); return; }
    }
    float by = cy + ch + 14;
    if (ui.Button({ W * 0.5f - 250, by, 230, 50 }, "Cambia le 3 palle", Pal::PanelHi, Pal::Text, 16)) { RollDraftThree(); SND(SFX_CLICK); }
    if (ui.Button({ W * 0.5f + 20, by, 230, 50 }, "Torna alla lobby", Pal::PanelHi, Pal::Text, 16)) Go(GameState::LOBBY);
}

void PallaGame::ScreenAim() {
    RenderArenaOverlay(activeMatch, curCam, ui); Hud();
    ui.Panel({ W * 0.5f - 235, 66, 470, 62 }, 18, { 10, 16, 32, 222 }, A(Pal::Cyan, 0.7f), 1.5f);
    ui.TextC("FASE DI MIRA", W * 0.5f, 86, 22, Pal::Cyan, true);
    ui.TextC("Trascina sullo schermo per puntare, poi premi LANCIA", W * 0.5f, 111, 14, Pal::Muted, false);
    float frac = Clamp01(aimTimer / 4.0f); Vector2 c = { 70, H - 64 };
    DrawCircleV(c, 40, { 10, 16, 32, 215 }); DrawRing(c, 30, 37, -90, -90 + 360 * frac, 48, aimTimer < 1.5f ? Pal::Red : Pal::Cyan);
    char tb[8]; std::snprintf(tb, sizeof(tb), "%d", (int)std::ceil(std::max(0.0f, aimTimer))); ui.TextC(tb, c.x, c.y, 28, Pal::Text, true);
    if (ui.Button({ W - 250.0f, H - 92.0f, 230, 70 }, "LANCIA!", Pal::Green, { 6, 30, 18, 255 }, 30)) { SND(SFX_CLICK); LaunchRound(); }
}

void PallaGame::SurvHud() {
    char sb[64]; std::snprintf(sb, sizeof(sb), "ONDATA %d  |  Record: %d", survWave, save.bestWave);
    ui.Panel({ W * 0.5f - 150, 60, 300, 30 }, 15, { 10, 16, 32, 215 }, A(Pal::Green, 0.7f), 1.3f);
    ui.TextC(sb, W * 0.5f, 75, 14, Pal::Green, true);
}

void PallaGame::ScreenArena() {
    RenderArenaOverlay(activeMatch, curCam, ui); DrawVignette(ui, 90);
    if (mode == GameMode::MODE_SURVIVAL) SurvHud();
    if (mode == GameMode::MODE_BRAWL && state == GameState::ARENA) {
        if (joyActive) { DrawCircleV(joyCenter, 46, { 34, 211, 238, 45 }); DrawRing(joyCenter, 44, 48, 0, 360, 32, { 34, 211, 238, 170 }); DrawCircleV(ui.in.pos, 18, { 34, 211, 238, 150 }); }
        else { DrawRing({ 105, H - 110 }, 38, 42, 0, 360, 32, { 255, 255, 255, 65 }); ui.TextC("MUOVI", 105, H - 110, 13, { 255, 255, 255, 110 }, true); }
        ui.Button({ W - 150.0f, H - 170.0f, 126.0f, 126.0f }, "ATTACCA!", Pal::Red, WHITE, 19);
    }
    if (killCam > 0.0f) { float a = Clamp01(killCam * 2.0f); ui.TextOut("K.O.!", W * 0.5f, H * 0.5f - 60, 96, A(Pal::Gold, a), 3.0f); }
    if (training) {
        TrainHud();
        if (state == GameState::ARENA) {
            if (ui.Button({ W - 204.0f, H - 302.0f, 184, 48 }, "Impostazioni", Pal::PanelHi, Pal::Gold, 16)) { trainSettings = true; SND(SFX_CLICK); }
            if (ui.Button({ W - 204.0f, H - 244.0f, 184, 48 }, "Riavvia round", Pal::PanelHi, Pal::Text, 16)) { StartTrainRound(); SND(SFX_CLICK); return; }
            { char spB[24]; std::snprintf(spB, sizeof(spB), "Velocità x%d", simSpeed); if (ui.Button({ W - 204.0f, H - 186.0f, 184, 48 }, spB, simSpeed > 1 ? Pal::Orange : Pal::PanelHi, simSpeed > 1 ? Color{ 40, 20, 4, 255 } : Pal::Text, 16)) { simSpeed = (simSpeed == 1) ? 2 : (simSpeed == 2 ? 4 : 1); SND(SFX_CLICK); } }
            if (ui.Button({ W - 204.0f, H - 128.0f, 184, 48 }, "Fine round", Pal::PanelHi, Pal::Cyan, 16)) { activeMatch.ended = true; activeMatch.winnerTeam = -1; OnRoundEnded(); return; }
            if (ui.Button({ W - 204.0f, H - 70.0f, 184, 48 }, "Esci dalla prova", { 120, 32, 48, 255 }, Pal::Text, 16)) { ExitTraining(); return; }
        } else {
            float k = Clamp01(roundBannerTimer * 4.0f), k2 = Clamp01((0.55f - roundBannerTimer) * 8.0f), a = std::min(k, k2);
            const TrainStat& st = trainStats[std::max(0, trainRound - 2)];
            DrawRectangle(0, (int)(H * 0.5f - 62), (int)std::ceil(W), 124, { 4, 6, 14, (unsigned char)(190 * a) });
            char t1[48]; std::snprintf(t1, sizeof(t1), "ROUND %d COMPLETATO", std::max(1, trainRound - 1)); ui.TextOut(t1, W * 0.5f, H * 0.5f - 10, 46, A(st.killed ? Pal::Green : Pal::Cyan, a), 2.2f);
            char t2[96]; if (st.killed) std::snprintf(t2, sizeof(t2), "Sacco distrutto in %.1fs  -  %.0f danni al secondo", st.time, (float)st.dmg / std::max(0.1f, st.time));
            else std::snprintf(t2, sizeof(t2), "Danno inflitto: %d su %d in %.0fs  -  %.0f danni al secondo", st.dmg, st.oppMax, st.time, (float)st.dmg / std::max(0.1f, st.time));
            ui.TextC(t2, W * 0.5f, H * 0.5f + 34, 17, A(Pal::Text, a), false);
        }
        return;
    }
    Hud();
    char tb[24]; int sec = (int)activeMatch.time; std::snprintf(tb, sizeof(tb), "%d:%02d", sec / 60, sec % 60); ui.TextC(tb, W * 0.5f, 72, 18, Pal::Muted, true);
    if (activeMatch.suddenDeath && state == GameState::ARENA) {
        float p = 0.6f + 0.4f * sinf(globalTime * 8.0f); ui.TextOut("MORTE IMPROVVISA", W * 0.5f, 104, 24, A(Pal::Red, p), 1.8f);
    }
    if (state == GameState::ARENA) {
        if (mode != GameMode::MODE_BRAWL) {
            char spB[24]; std::snprintf(spB, sizeof(spB), "Velocità x%d", simSpeed);
            if (ui.Button({ W - 204.0f, H - 128.0f, 184, 48 }, spB, simSpeed > 1 ? Pal::Orange : Pal::PanelHi, simSpeed > 1 ? Color{ 40, 20, 4, 255 } : Pal::Text, 16)) { simSpeed = (simSpeed == 1) ? 2 : (simSpeed == 2 ? 4 : 1); SND(SFX_CLICK); }
            if (ui.Button({ W - 204.0f, H - 70.0f, 184, 48 }, "Abbandona", { 120, 32, 48, 255 }, Pal::Text, 16)) Go(GameState::LOBBY);
        } else {
            if (ui.Button({ 14.0f, 76.0f, 130, 38 }, "Abbandona", { 120, 32, 48, 230 }, Pal::Text, 14)) Go(GameState::LOBBY);
        }
    } else {
        float k = Clamp01(roundBannerTimer * 4.0f), k2 = Clamp01((0.55f - roundBannerTimer) * 8.0f); bool won = lastRoundWinner == 0; Color c = won ? Pal::Green : Pal::Red;
        DrawRectangle(0, (int)(H * 0.5f - 62), (int)std::ceil(W), 124, { 4, 6, 14, (unsigned char)(190 * std::min(k, k2)) });
        ui.TextOut(won ? "ROUND VINTO!" : "ROUND PERSO", W * 0.5f, H * 0.5f - 8, 52, A(c, std::min(k, k2)), 2.4f);
        char sb[48]; std::snprintf(sb, sizeof(sb), "Cuori:  tu %d   -   nemico %d", allyHearts, enemyHearts); ui.TextC(sb, W * 0.5f, H * 0.5f + 34, 18, A(Pal::Text, std::min(k, k2)), false);
    }
}

void PallaGame::ScreenUpgrade() {
    static const char* uN[4] = { "+25 HP MAX", "+2 DANNO", "+12% VELOCITÀ", "+3 HP/s REGEN" };
    static const char* uD[4] = { "La tua palla resiste molto di più.", "Ogni colpo fa più male.", "Rimbalzi più rapidi per tutto il torneo.", "Ti curi lentamente durante il round." };
    const Color uc[4] = { Pal::Red, Pal::Orange, Pal::Cyan, Pal::Green };
    Hud(); ui.TextC("SCEGLI UN POTENZIAMENTO", W * 0.5f, 100, 32, Pal::Text, true);
    ui.TextC("Resta con te fino alla fine del torneo.", W * 0.5f, 134, 16, Pal::Muted, false);
    float uw = 260, gap = 20, sx = W * 0.5f - (uw * 3 + gap * 2) * 0.5f;
    for (int i = 0; i < 3; i++) {
        int o = upgOptions[i]; Rectangle r = { sx + i * (uw + gap), 180, uw, 230 }; bool held = ui.Held(r); Rectangle q = r; if (held) q.y += 2;
        ui.Panel(q, 20, { 18, 26, 48, 248 }, held ? uc[o] : A(uc[o], 0.6f), held ? 3.0f : 2.0f);
        ui.TextC(uN[o], q.x + uw * 0.5f, q.y + 130, 22, Pal::Text, true);
        ui.Wrap(uD[o], q.x + 22, q.y + 160, uw - 44, 14.5f, Pal::Muted, true, false, 3);
        if (ui.Click(r)) {
            if (o == 0) upgHp += 25; else if (o == 1) upgDmg += 2; else if (o == 2) upgSpd += 0.12f; else upgRegen += 3.0f;
            SND(SFX_WIN); PrepareNextRound(); return;
        }
    }
}

void PallaGame::ScreenResult() {
    if (training) {
        DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 3, 5, 12, 175 });
        Rectangle r = { W * 0.5f - 330, std::max(10.0f, H * 0.5f - 262), 660, 524 }; ui.Panel(r, 26, { 16, 23, 42, 252 }, Pal::Green, 2.5f);
        DrawRectangleRounded({ r.x + 4, r.y + 4, r.width - 8, 92 }, 0.2f, 10, A(Pal::Green, 0.12f));
        ui.TextC("PROVA COMPLETATA", r.x + r.width * 0.5f, r.y + 36, 36, Pal::Green, true);
        ui.TextC(ui.Fit(trainBall.name, r.width - 60, 18, true).c_str(), r.x + r.width * 0.5f, r.y + 70, 18, Pal::Text, true);
        float totDps = 0.0f; static const Color rc3[3] = { { 34, 211, 238, 255 }, { 245, 180, 25, 255 }, { 244, 114, 182, 255 } };
        for (int i = 0; i < 3; i++) {
            const TrainStat& st = trainStats[i]; float y = r.y + 110 + i * 46.0f, dps = (float)st.dmg / std::max(0.1f, st.time); totDps += dps;
            ui.Panel({ r.x + 26, y, r.width - 52, 40 }, 12, { 22, 30, 54, 255 }, { 60, 78, 120, 140 }, 1.0f, false);
            char a2[24]; std::snprintf(a2, sizeof(a2), "Round %d", i + 1); ui.Text(a2, r.x + 50, y + 10, 16, Pal::Muted, true);
            char b2[80]; if (st.killed) std::snprintf(b2, sizeof(b2), "Distrutto in %.1fs", st.time); else std::snprintf(b2, sizeof(b2), "Danno %d su %d in %.0fs", st.dmg, st.oppMax, st.time);
            ui.Text(b2, r.x + 150, y + 10, 16, st.killed ? Pal::Green : Pal::Orange, true);
            char c2[32]; std::snprintf(c2, sizeof(c2), "%.0f / s", dps); ui.TextR(c2, r.x + r.width - 42, y + 10, 16, Pal::Text, true);
        }
        char m2[64]; std::snprintf(m2, sizeof(m2), "Media: %.0f danni al secondo", totDps / 3.0f); ui.TextC(m2, r.x + r.width * 0.5f, r.y + 262, 17, Pal::Gold, true);
        Rectangle gr = { r.x + 26, r.y + 284, r.width - 52, 150 }; ui.Panel(gr, 12, { 12, 18, 34, 255 }, { 50, 64, 100, 200 }, 1.2f, false);
        Rectangle pl = { gr.x + 44, gr.y + 14, gr.width - 62, gr.height - 36 }; float maxT = 5.0f; int maxD = 1;
        for (int i = 0; i < 3; i++) { maxT = std::max(maxT, trainStats[i].time); maxD = std::max(maxD, trainStats[i].oppMax); }
        for (int i = 0; i < 3; i++) {
            const auto& cv = trainCurve[i]; if (cv.empty()) continue; Vector2 prev = { pl.x, pl.y + pl.height };
            for (size_t k = 0; k < cv.size(); k++) {
                float t = (k + 1 == cv.size()) ? trainStats[i].time : (float)(k + 1) * 0.5f;
                Vector2 p = { pl.x + pl.width * std::min(1.0f, t / maxT), pl.y + pl.height * (1.0f - std::min(1.0f, cv[k] / (float)maxD)) };
                DrawLineEx(prev, p, 2.6f, rc3[i]); prev = p;
            }
        }
        const char* back = trainReturn == GameState::AI_CHAT ? "TORNA ALL'AI STUDIO" : (trainReturn == GameState::EDIT ? "TORNA ALL'EDITOR" : (trainReturn == GameState::COLLECTION ? "TORNA ALL'ELENCO" : "TORNA ALLA LOBBY"));
        if (ui.Button({ r.x + 26, r.y + r.height - 70, 190, 54 }, "RIFAI 3 ROUND", Pal::Green, { 6, 30, 18, 255 }, 17)) { BallDef keep = trainBall; GameState ret = trainReturn; StartTraining(keep, ret); return; }
        if (ui.Button({ r.x + 226, r.y + r.height - 70, 190, 54 }, "Impostazioni", Pal::PanelHi, Pal::Gold, 16)) { BallDef keep = trainBall; GameState ret = trainReturn; StartTraining(keep, ret); trainSettings = true; return; }
        if (ui.Button({ r.x + r.width - 236, r.y + r.height - 70, 210, 54 }, back, Pal::PanelHi, Pal::Text, 14.5f)) { ExitTraining(); return; }
        return;
    }
    bool won = resultInfo.won; Color c = won ? Pal::Green : Pal::Red; Rectangle r = { W * 0.5f - 290, H * 0.5f - 190, 580, 380 };
    ui.Panel(r, 26, { 16, 23, 42, 252 }, c, 2.5f);
    DrawRectangleRounded({ r.x + 4, r.y + 4, r.width - 8, 120 }, 0.2f, 10, A(c, 0.14f));
    ui.TextC(won ? "VITTORIA!" : "SCONFITTA", r.x + r.width * 0.5f, r.y + 62, 54, c, true);
    char b[64]; std::snprintf(b, sizeof(b), "Cuori finali:  tu %d   -   nemico %d", allyHearts, enemyHearts); ui.TextC(b, r.x + r.width * 0.5f, r.y + 120, 16, Pal::Muted, false);
    std::snprintf(b, sizeof(b), "+%d XP", resultInfo.xp); ui.Pill({ r.x + 70, r.y + 156, 120, 34 }, b, Pal::Gold, { 30, 20, 2, 255 }, 18);
    if (mode == GameMode::MODE_RANKED) { std::snprintf(b, sizeof(b), "%+d RP", resultInfo.rpDelta); ui.Pill({ r.x + 200, r.y + 156, 120, 34 }, b, resultInfo.rpDelta >= 0 ? Pal::Cyan : Pal::Red, { 8, 14, 24, 255 }, 18); }
    if (resultInfo.levelUp) { std::snprintf(b, sizeof(b), "LIVELLO %d!", save.level); ui.Pill({ r.x + 330, r.y + 156, 180, 34 }, b, Pal::Purple, WHITE, 18); }
    if (ui.Button({ r.x + 36, r.y + r.height - 100, 244, 66 }, "RIGIOCA", Pal::Green, { 6, 30, 18, 255 }, 24)) StartNewMatch();
    if (ui.Button({ r.x + r.width - 280, r.y + r.height - 100, 244, 66 }, "LOBBY", Pal::PanelHi, Pal::Text, 22)) Go(GameState::LOBBY);
}

void PallaGame::ScreenSettings() {
    DrawRectangle(0, 0, (int)std::ceil(W), 58, { 8, 12, 24, 235 }); DrawRectangle(0, 57, (int)std::ceil(W), 1, { 255, 255, 255, 26 });
    if (ui.Button({ 14, 9, 118, 40 }, "Indietro", Pal::PanelHi, Pal::Text, 16)) { Go(GameState::LOBBY); return; }
    ui.Text("IMPOSTAZIONI", 148, 14, 26, Pal::Text, true);
    Rectangle r = { W * 0.5f - 340, 74, 680, H - 90 }; ui.Panel(r, 20, { 14, 20, 38, 240 }, Pal::Border, 1.3f);
    float x = r.x + 30, w = r.width - 60, y = r.y + 22; bool ch = false;
    float v = StatRow(950, "VOLUME EFFETTI & MUSICA", opt.volume * 100.0f, 0, 100, 0, 100, 5, "%.0f", Pal::Cyan, { x, y, w - 150, 62 }, true, &ch); if (ch) { opt.volume = v / 100.0f; ApplySettings(); WriteSettings(); }
    if (ui.Button({ x + w - 130, y + 14, 130, 40 }, soundOn ? "Audio ON" : "Audio OFF", soundOn ? Color{ 28, 92, 62, 255 } : Pal::PanelHi, Pal::Text, 15)) { soundOn = !soundOn; WriteSettings(); }
    y += 74; ui.Text("FLUIDITÀ (FPS)", x, y, 12, Pal::Muted, true);
    static const int fpsv[3] = { 30, 60, 120 }; static const char* fpsn[3] = { "30", "60 (consigliato)", "120 (Galaxy A36)" };
    for (int i = 0; i < 3; i++) if (ui.Chip({ x + i * ((w - 16) / 3.0f + 8), y + 18, (w - 16) / 3.0f, 34 }, fpsn[i], Pal::Green, opt.fps == fpsv[i], 13.5f)) { opt.fps = fpsv[i]; ApplySettings(); WriteSettings(); }
    y += 72; ui.Text("TEMA ARENA", x, y, 12, Pal::Muted, true);
    static const char* thn[4] = { "Neon", "Lava", "Ghiaccio", "Foresta" }; const Color thc[4] = { Pal::Cyan, Pal::Orange, { 150, 220, 255, 255 }, Pal::Green };
    for (int i = 0; i < 4; i++) if (ui.Chip({ x + i * ((w - 24) / 4.0f + 8), y + 18, (w - 24) / 4.0f, 34 }, thn[i], thc[i], opt.theme == i, 14)) { opt.theme = i; ApplySettings(); WriteSettings(); }
    y += 70;
    if (ui.Button({ x, y, w / 2 - 6, 40 }, opt.killcam ? "Rallenty ultimo colpo: SÌ" : "Rallenty ultimo colpo: NO", opt.killcam ? Color{ 28, 92, 62, 255 } : Pal::PanelHi, Pal::Text, 14)) { opt.killcam = !opt.killcam; WriteSettings(); }
    if (ui.Button({ x + w / 2 + 6, y, w / 2 - 6, 40 }, opt.vibration ? "Vibrazione: SÌ" : "Vibrazione: NO", opt.vibration ? Color{ 28, 92, 62, 255 } : Pal::PanelHi, Pal::Text, 14)) { opt.vibration = !opt.vibration; WriteSettings(); if (opt.vibration) NativeVibrate(40); }
    y += 48;
    if (ui.Button({ x, y, w / 2 - 6, 40 }, opt.musicOn ? "Musica: SÌ" : "Musica: NO", opt.musicOn ? Color{ 28, 92, 62, 255 } : Pal::PanelHi, Pal::Text, 14)) { opt.musicOn = !opt.musicOn; WriteSettings(); }
    if (ui.Button({ x + w / 2 + 6, y, w / 2 - 6, 40 }, opt.freePick ? "Scelta palla: Scegli tu (tutte)" : "Scelta palla: 3 casuali", opt.freePick ? Color{ 34, 72, 128, 255 } : Pal::PanelHi, Pal::Text, 13.5f)) { opt.freePick = !opt.freePick; WriteSettings(); }
    y += 48;
    if (ui.Button({ x, y, w, 40 }, opt.skipAim ? "Fase di mira: SALTATA (subito in battaglia!)" : "Fase di mira: ATTIVA (4s prima di partire)", opt.skipAim ? Color{ 28, 92, 62, 255 } : Pal::PanelHi, Pal::Text, 14)) { opt.skipAim = !opt.skipAim; WriteSettings(); }
}