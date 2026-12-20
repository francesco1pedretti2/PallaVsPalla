#include "game.hpp"
#include "local_llm.hpp"
#include "render.hpp"
#include "ui_helpers.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

static const float MX = 28.0f; // margine laterale sicuro (Galaxy A36 20:9)

void PallaGame::TopBar() {
    DrawRectangle(0, 0, (int)std::ceil(W), 60, { 4, 8, 14, 240 });
    DrawRectangle(0, 58, (int)std::ceil(W), 2, Pal::Cyan);
    ui.Orb(MX + 16, 30, 14, Pal::Cyan);
    ui.GlitchText("PALLA_VS_PALLA", MX + 38, 15, 24, Pal::Cyan, globalTime);
    // Chip palette rapide (stile Music Engine)
    float tx = W - MX;
    tx -= 82; if (ui.Button({ tx, 12, 82, 36 }, soundOn ? "SFX ON" : "SFX OFF", Pal::PanelHi, Pal::Text, 12.5f)) { soundOn = !soundOn; WriteSettings(); SND(SFX_CLICK); }
    tx -= 86; if (ui.Button({ tx, 12, 80, 36 }, "OPZIONI", Pal::PanelHi, Pal::Gold, 12.5f)) Go(GameState::SETTINGS);
    tx -= 126; ui.Panel({ tx, 12, 120, 36 }, 4, Pal::Panel, Pal::Border, 1.4f, false);
    { char lv[20]; std::snprintf(lv, sizeof(lv), "LV %d", save.level); ui.Text(lv, tx + 8, 21, 13, Pal::Gold, true);
      ui.Bar({ tx + 52, 26, 60, 8 }, (float)save.xp / (float)std::max(1, save.level * 100), Pal::Gold, { 18, 24, 34, 255 }); }
    tx -= 10;
    float chipStart = std::max(MX + 275.0f, tx - 310.0f);
    float cw = std::min(50.0f, (tx - chipStart) / 6.0f - 4.0f);
    if (cw >= 32.0f) {
        for (int i = 0; i < 6; i++) {
            float cx = tx - (6 - i) * (cw + 4.0f);
            if (ui.Chip({ cx, 16, cw, 28 }, Pal::ThemeName(i), Pal::Cyan, opt.theme == i, 9.5f)) {
                opt.theme = i; ApplySettings(); WriteSettings(); SND(SFX_CLICK);
            }
        }
    }
}

void PallaGame::Rail() {
    float rw = 162.0f;
    Rectangle r = { MX, 72, rw, H - 86 }; ui.Panel(r, 4, Pal::Panel, Pal::Border, 1.6f);
    float bx = r.x + 10, bw = rw - 20;
    if (ui.Button({ bx, 84, bw, 46 }, "BATTAGLIA", state == GameState::LOBBY ? Pal::Cyan : Pal::PanelHi, state == GameState::LOBBY ? Color{ 4, 12, 16, 255 } : Pal::Text, 14.5f)) Go(GameState::LOBBY);
    int live = 0; for (const auto& b : GetBallCatalog()) if (!b.deleted) live++;
    char nb[32]; std::snprintf(nb, sizeof(nb), "PALLE (%d)", live);
    if (ui.Button({ bx, 138, bw, 46 }, nb, state == GameState::COLLECTION ? Pal::Cyan : Pal::PanelHi, state == GameState::COLLECTION ? Color{ 4, 12, 16, 255 } : Pal::Text, 14.5f)) { Go(GameState::COLLECTION); collScroll = 0; }
    if (ui.Button({ bx, 192, bw, 46 }, "CLASSIFICA", state == GameState::TIER ? Pal::Cyan : Pal::PanelHi, state == GameState::TIER ? Color{ 4, 12, 16, 255 } : Pal::Gold, 14.5f)) Go(GameState::TIER);
    if (ui.Button({ bx, 246, bw, 46 }, "ACCOUNT", state == GameState::ACCOUNT ? Pal::Pink : Pal::PanelHi, state == GameState::ACCOUNT ? WHITE : Pal::Pink, 14.5f)) { accErr.clear(); Go(GameState::ACCOUNT); }

    Rectangle p = { bx, r.y + r.height - 148, bw, 136 }; ui.Panel(p, 4, Pal::PanelHi, A(Pal::Pink, 0.7f), 1.2f, false);
    ui.Text(ui.Fit(activeAccount, bw - 16, 13, true).c_str(), p.x + 10, p.y + 8, 13, Pal::Pink, true);
    char b[40];
    std::snprintf(b, sizeof(b), "WIN: %d", save.wins); ui.Text(b, p.x + 10, p.y + 34, 14, Pal::Text);
    std::snprintf(b, sizeof(b), "SERIE: %d", save.streak); ui.Text(b, p.x + 10, p.y + 58, 14, Pal::Text);
    std::snprintf(b, sizeof(b), "RP: %d", save.rp); ui.Text(b, p.x + 10, p.y + 82, 14, Pal::Gold, true);
    std::snprintf(b, sizeof(b), "TOP SHOW: #%d", save.bestRank); ui.Text(b, p.x + 10, p.y + 106, 12.5f, Pal::Green, true);
}

void PallaGame::Toast() {
    if (toastTimer <= 0.0f || toastMsg.empty()) return;
    float a = Clamp01(toastTimer * 2.0f); Vector2 m = ui.Measure(toastMsg.c_str(), 15, true); float w = std::min(W - 60.0f, m.x + 40.0f);
    Rectangle r = { W * 0.5f - w * 0.5f, H - 72.0f, w, 40 };
    ui.Panel(r, 4, A(Pal::PanelHi, a), A(Pal::Cyan, a), 1.8f, false);
    ui.TextC(ui.Fit(toastMsg, w - 24, 15, true).c_str(), r.x + w * 0.5f, r.y + 20, 15, A(Pal::Text, a), true);
}

void PallaGame::Hearts(float x, float y, int n, bool right) {
    for (int i = 0; i < 3; i++) { float cx = right ? x - 10 - i * 26.0f : x + 10 + i * 26.0f; ui.Heart(cx, y, 8.5f, i < n ? Pal::Pink : Color{ 42, 48, 68, 255 }); }
}

void PallaGame::Hud() {
    Rectangle l = { MX, 12, 232, 54 }; ui.Panel(l, 4, Pal::Panel, A(Pal::Green, 0.8f), 1.6f, false);
    ui.Text("TU", l.x + 12, l.y + 6, 12, Pal::Green, true);
    if (selectedPrimary) ui.TextR(ui.Fit(selectedPrimary->name, 150, 13).c_str(), l.x + l.width - 12, l.y + 6, 13, Pal::Muted);
    Hearts(l.x + 14, l.y + 36, allyHearts, false);
    Rectangle rr = { W - MX - 232.0f, 12, 232, 54 }; ui.Panel(rr, 4, Pal::Panel, A(Pal::Pink, 0.8f), 1.6f, false);
    ui.TextR("NEMICO", rr.x + rr.width - 12, rr.y + 6, 12, Pal::Pink, true);
    if (!roundEnemies.empty() && roundEnemies[0].first) ui.Text(ui.Fit(roundEnemies[0].first->name, 150, 13).c_str(), rr.x + 12, rr.y + 6, 13, Pal::Muted);
    Hearts(rr.x + rr.width - 14, rr.y + 36, enemyHearts, true);
    char rb[24]; std::snprintf(rb, sizeof(rb), "ROUND %d", roundNum);
    ui.Panel({ W * 0.5f - 78, 12, 156, 38 }, 4, Pal::Panel, Pal::Border, 1.4f, false);
    ui.TextC(rb, W * 0.5f, 31, 16, Pal::Cyan, true);
}

void PallaGame::ShowdownHud() {
    int cubes = activeMatch.fighters.empty() ? 0 : activeMatch.fighters[0].cubes;
    char sb[64]; std::snprintf(sb, sizeof(sb), "RIMASTI: %d / 10   |   CUBI: %d", activeMatch.aliveTotal, cubes);
    ui.Panel({ W * 0.5f - 170, 12, 340, 38 }, 4, Pal::Panel, Pal::Green, 1.8f, false);
    ui.TextC(sb, W * 0.5f, 31, 15.5f, Pal::Green, true);
    char gb[32]; std::snprintf(gb, sizeof(gb), "GAS: %.0fm", activeMatch.gasRadius);
    ui.Pill({ W * 0.5f - 54, 54, 108, 22 }, gb, { 18, 56, 28, 230 }, { 120, 255, 140, 255 }, 11.5f);
}

void PallaGame::StatBars(const BallDef* d, Rectangle r) {
    struct Row { const char* n; float v, mx; Color c; char t[16]; } rows[3] = {
        { "HP", (float)d->hp, 200.0f, Pal::Pink, "" }, { "DMG", (float)d->dmg, 40.0f, Pal::Gold, "" }, { "VEL", d->speedMult, 2.0f, Pal::Cyan, "" } };
    std::snprintf(rows[0].t, 16, "%d", d->hp); std::snprintf(rows[1].t, 16, "%d", d->dmg); std::snprintf(rows[2].t, 16, "%.2f", d->speedMult);
    for (int i = 0; i < 3; i++) {
        float y = r.y + i * (r.height / 3.0f);
        ui.Text(rows[i].n, r.x, y, 12, Pal::Muted, true); ui.TextR(rows[i].t, r.x + r.width, y - 1, 13, Pal::Text, true);
        ui.Bar({ r.x, y + 17, r.width, 8 }, rows[i].v / rows[i].mx, rows[i].c, { 16, 22, 34, 255 });
    }
}

int PallaGame::BallCard(const BallDef* def, Rectangle r, bool hl, bool showDesc, int buttons) {
    Color rc = RarityColor(def->rarity); bool held = ui.Held(r) && buttons == 0;
    Rectangle q = r; if (held) q.y += 2;
    ui.Panel(q, 4, held ? Pal::PanelHi : Pal::Panel, hl ? rc : A(rc, 0.72f), hl ? 2.6f : 1.5f);
    float s = std::min(q.width - 20.0f, std::min(112.0f, q.height * 0.44f));
    Rectangle sp = { q.x + q.width * 0.5f - s * 0.5f, q.y + 8, s, s };
    const RenderTexture2D* rt = GetSprite(def);
    if (rt) DrawSprite(*rt, sp); else ui.Orb(sp.x + s * 0.5f, sp.y + s * 0.5f, s * 0.3f, def->color);
    const char* rn = RarityName(def->rarity); float pw = ui.Measure(rn, 10.5f, true).x + 14;
    ui.Pill({ q.x + 8, q.y + 8, pw, 18 }, rn, rc, Color{ 8, 12, 20, 255 }, 10.5f);
    if (!def->pyCode.empty()) ui.Pill({ q.x + q.width - 42, q.y + 8, 34, 18 }, "PY3", Pal::Blue, Color{ 4, 10, 18, 255 }, 10.5f);
    else if (def->isCustom) ui.Pill({ q.x + q.width - 36, q.y + 8, 28, 18 }, "AI", Pal::Cyan, Color{ 4, 10, 18, 255 }, 10.5f);
    float ny = q.y + 8 + s + 6;
    ui.TextC(ui.Fit(def->name, q.width - 16, 17, true).c_str(), q.x + q.width * 0.5f, ny + 8, 17, Pal::Text, true);
    char st[40]; std::snprintf(st, sizeof(st), "HP %d   DMG %d", def->hp, def->dmg);
    ui.TextC(st, q.x + q.width * 0.5f, ny + 29, 13, Pal::Cyan, true);
    auto bIt = ballStats.find(def->id);
    if (bIt != ballStats.end() && (bIt->second.wins + bIt->second.losses) > 0) {
        char bs[24]; std::snprintf(bs, sizeof(bs), "%dV-%dS", bIt->second.wins, bIt->second.losses);
        ui.Pill({ q.x + q.width - 54, q.y + 30, 46, 16 }, bs, Pal::PanelHi, Pal::Gold, 10.0f);
    }
    float bottom = q.y + q.height - (buttons ? 42.0f : 8.0f);
    if (showDesc && bottom - (ny + 42) > 16) ui.Wrap(def->desc, q.x + 12, ny + 44, q.width - 24, 12, Pal::Muted, true, false, std::max(1, (int)((bottom - ny - 44) / 15.0f)));
    int res = 0;
    if (buttons == 1) {
        float bw = (q.width - 20 - 6) / 2.0f;
        if (ui.Button({ q.x + 10, q.y + q.height - 36, bw, 28 }, "PROVA", { 12, 96, 62, 255 }, WHITE, 12.5f)) res = 2;
        if (ui.Button({ q.x + 10 + bw + 6, q.y + q.height - 36, bw, 28 }, "MODIFICA", Pal::PanelHi, Pal::Cyan, 12.5f)) res = 1;
    } else if (buttons == 2) {
        if (ui.Button({ q.x + 10, q.y + q.height - 36, q.width - 20, 28 }, "PROVA", { 12, 96, 62, 255 }, WHITE, 13)) res = 2;
    }
    return res;
}

void PallaGame::ScreenLobby() {
    DrawRectangleGradientH(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 5, 5, 8, 225 }, { 5, 5, 8, 120 });
    TopBar(); Rail();
    float cx = MX + 178.0f, cw = W - cx - MX;
    ui.GlitchText("SCEGLI MODALITÀ", cx, 72, 24, Pal::Cyan, globalTime);
    ui.Text("7 modalità arcade — inclusa Sopravvivenza Showdown (10 palle, cubi e gas)!", cx, 102, 13.5f, Pal::Muted);

    // Riga 1: 4 card grandi (1v1, 2v2, Fusion, Rank)
    float gap = 14, mw4 = (cw - gap * 3) / 4.0f, mh = 128, top = 132;
    for (int i = 0; i < 4; i++) {
        Rectangle r = { cx + i * (mw4 + gap), top, mw4, mh }; Color ac = ModeAccent(i); bool sel = ((int)mode == i);
        ui.Panel(r, 4, sel ? Mix(Pal::Panel, ac, 0.16f) : Pal::Panel, sel ? ac : Pal::Border, sel ? 2.6f : 1.3f);
        DrawRectangle((int)r.x, (int)r.y, 5, (int)r.height, ac);
        ui.Text(kModeTag[i], r.x + r.width - ui.Measure(kModeTag[i], 22, true).x - 10, r.y + 8, 22, A(ac, 0.36f), true);
        ui.Text(kModeName[i], r.x + 14, r.y + 14, 17, Pal::Text, true);
        ui.Wrap(kModeDesc[i], r.x + 14, r.y + 42, r.width - 26, 13, Pal::Muted, true, false, 3);
        if (sel) ui.Pill({ r.x + 14, r.y + r.height - 28, 86, 18 }, "ATTIVA", ac, Color{ 6, 10, 14, 255 }, 10.5f);
        if (ui.Click(r)) { mode = (GameMode)i; SND(SFX_CLICK); }
    }
    // Riga 2: 3 card extra-large (Torneo, Boss, Showdown)
    float mw3 = (cw - gap * 2) / 3.0f, top2 = top + mh + gap;
    for (int i = 0; i < 3; i++) {
        int mi = 4 + i;
        Rectangle r = { cx + i * (mw3 + gap), top2, mw3, mh }; Color ac = ModeAccent(mi); bool sel = ((int)mode == mi);
        ui.Panel(r, 4, sel ? Mix(Pal::Panel, ac, 0.18f) : Pal::Panel, sel ? ac : Pal::Border, sel ? 2.6f : 1.3f);
        DrawRectangle((int)r.x, (int)r.y, 5, (int)r.height, ac);
        ui.Text(kModeTag[mi], r.x + r.width - ui.Measure(kModeTag[mi], 24, true).x - 12, r.y + 8, 24, A(ac, 0.36f), true);
        ui.Text(kModeName[mi], r.x + 14, r.y + 14, 18, Pal::Text, true);
        ui.Wrap(kModeDesc[mi], r.x + 14, r.y + 42, r.width - 26, 13, Pal::Muted, true, false, 3);
        if (sel) ui.Pill({ r.x + 14, r.y + r.height - 28, 86, 18 }, "ATTIVA", ac, Color{ 6, 10, 14, 255 }, 10.5f);
        if (ui.Click(r)) { mode = (GameMode)mi; SND(SFX_CLICK); }
    }
    float my = top2 + mh + 16;
    if (ui.Button({ cx, my, cw * 0.44f, 44 }, (std::string("MUTATORE: ") + kMutName[mutator]).c_str(), mutator ? Mix(Pal::PanelHi, Pal::Gold, 0.25f) : Pal::PanelHi, mutator ? Pal::Gold : Pal::Muted, 14.5f)) { mutator = (mutator + 1) % 8; SND(SFX_CLICK); }
    if (ui.Button({ cx + cw * 0.46f, my, cw * 0.54f, 76 }, "[ GIOCA ]", Pal::Cyan, Color{ 4, 14, 18, 255 }, 32)) StartNewMatch();
    ui.Text(kMutTip[mutator], cx + 4, my + 52, 13, Pal::Dim);
}

void PallaGame::ScreenCollection() {
    DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 5, 5, 8, 175 });
    TopBar(); Rail();
    float cx = MX + 178.0f, cw = W - cx - MX;
    ui.GlitchText("ELENCO PALLE", cx, 72, 22, Pal::Cyan, globalTime);
    const char* names[7] = { "TUTTE", RarityName(Rarity::Raro), RarityName(Rarity::SuperRaro), RarityName(Rarity::Epico), RarityName(Rarity::Mitico), RarityName(Rarity::Leggendario), RarityName(Rarity::Ultra) };
    float fx = cx, fy = 104;
    for (int i = 0; i < 7; i++) {
        float w = ui.Measure(names[i], 11.5f, true).x + 18; Color c = (i == 0) ? Pal::Cyan : RarityColor((Rarity)(i - 1));
        if (ui.Chip({ fx, fy, w, 26 }, names[i], c, rarFilter == i - 1, 11.5f)) { rarFilter = i - 1; collScroll = 0; SND(SFX_CLICK); }
        fx += w + 5;
    }
    if (ui.Chip({ fx, fy, 78, 26 }, "SOLO MIE", Pal::Pink, collMineOnly, 11.5f)) { collMineOnly = !collMineOnly; collScroll = 0; SND(SFX_CLICK); }

    Rectangle sr = { cx + cw - 332, 70, 206, 28 };
    ui.Panel(sr, 4, Pal::PanelHi, collFocus == 1 ? Pal::Cyan : Pal::Border, 1.3f, false);
    if (collSearch.empty()) ui.Text("Cerca palla...", sr.x + 10, sr.y + 6, 13.5f, Pal::Dim);
    else ui.Text(ui.Fit(collSearch, sr.width - 32, 13.5f).c_str(), sr.x + 10, sr.y + 6, 13.5f, Pal::Text);
    if (ui.Click(sr)) {
#ifdef __ANDROID__
        nativeTarget = 7; OpenNativeInputDialog("Cerca palla per nome", collSearch);
#else
        collFocus = 1;
#endif
    }
    if (!collSearch.empty() && ui.Button({ sr.x + sr.width - 24, sr.y + 2, 22, 24 }, "X", Pal::Panel, Pal::Red, 12)) { collSearch.clear(); collScroll = 0; }
    if (ui.Button({ cx + cw - 118, 70, 118, 28 }, "IMPORTA", Pal::PanelHi, Pal::Cyan, 13)) { if (ImportBall()) collScroll = 1e6f; }

    Rectangle area = { cx, 140, cw, H - 152 };
    int cols = std::max(3, (int)((cw + 12) / 206.0f)); float gap = 12, cwid = (cw - gap * (cols - 1)) / cols, ch = 258;
    std::string qLow = collSearch; for (char& c : qLow) c = (char)std::tolower((unsigned char)c);
    std::vector<const BallDef*> items;
    for (const auto& b : GetBallCatalog()) {
        if (b.deleted) continue;
        if (rarFilter >= 0 && (int)b.rarity != rarFilter) continue;
        if (collMineOnly && !b.isCustom && !editedIds.count(b.id)) continue;
        if (!qLow.empty()) { std::string nl = b.name; for (char& c : nl) c = (char)std::tolower((unsigned char)c); if (nl.find(qLow) == std::string::npos) continue; }
        items.push_back(&b);
    }
    int total = (int)items.size() + 2, rows = (total + cols - 1) / cols;
    float maxScroll = std::max(0.0f, rows * (ch + gap) + 8 - area.height);
    const InputState& in = ui.in;
    if (ui.enabled && ui.Inside(area, in.pos)) collScroll -= in.wheel * 60.0f;
    if (ui.enabled && in.down && ui.Inside(area, in.pressPos)) collScroll -= in.dragDy;
    collScroll = std::max(0.0f, std::min(maxScroll, collScroll));
    ui.ScissorBegin(area);
    for (int i = 0; i < total; i++) {
        Rectangle r = { area.x + (i % cols) * (cwid + gap), area.y + (i / cols) * (ch + gap) - collScroll + 4, cwid, ch };
        if (r.y > area.y + area.height || r.y + r.height < area.y) continue;
        bool visible = ui.Inside(area, in.pos);
        if (i == 0) {
            ui.Panel(r, 4, Pal::Panel, Pal::Cyan, 2.2f);
            ui.TextC("+", r.x + r.width * 0.5f, r.y + 72, 64, Pal::Cyan, true);
            ui.TextC("CREA CON AI", r.x + r.width * 0.5f, r.y + 148, 18, Pal::Text, true);
            ui.Wrap("Gemini Online, Locale 0ms o Qwen 0.5B.", r.x + 14, r.y + 174, r.width - 28, 12.5f, Pal::Muted, true, false, 3);
            if (ui.Click(r) && visible) { OpenAiChatStudio(); break; }
        } else if (i == 1) {
            ui.Panel(r, 4, Pal::Panel, Pal::Green, 2.2f);
            ui.TextC("PY", r.x + r.width * 0.5f, r.y + 72, 48, Pal::Green, true);
            ui.TextC("CREA DA ZERO", r.x + r.width * 0.5f, r.y + 148, 18, Pal::Text, true);
            ui.Wrap("Editor libero + vero Python 3 (PocketPy).", r.x + 14, r.y + 174, r.width - 28, 12.5f, Pal::Muted, true, false, 3);
            if (ui.Click(r) && visible) { OpenEditorForNew(); break; }
        } else {
            const BallDef* d = items[i - 2];
            int act = BallCard(d, r, false, true, 1);
            if (act && visible) { if (act == 1) OpenEditor(const_cast<BallDef*>(d)); else StartTraining(*d, GameState::COLLECTION); break; }
        }
    }
    ui.ScissorEnd();
    if (collScroll > 1e5f) collScroll = maxScroll;
}

void PallaGame::ScreenAccount() {
    DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 5, 5, 8, 210 });
    TopBar(); Rail();
    float cx = MX + 178.0f, cw = W - cx - MX;
    ui.GlitchText("ACCOUNT & BACKUP", cx, 72, 24, Pal::Pink, globalTime);
    ui.Text("Ogni account conserva le proprie palle create, gli script Python 3 e i trofei.", cx, 102, 13.5f, Pal::Muted);

    // Colonna sinistra: Crea nuovo account + Backup
    float lw = (cw - 16) * 0.48f;
    Rectangle box = { cx, 132, lw, H - 150 };
    ui.Panel(box, 4, Pal::Panel, Pal::Cyan, 1.8f);
    ui.Text("NUOVO ACCOUNT", box.x + 18, box.y + 14, 15, Pal::Cyan, true);
    Rectangle nf = { box.x + 18, box.y + 42, box.width - 36, 40 };
    ui.Panel(nf, 4, Pal::PanelHi, accFocus == 1 ? Pal::Cyan : Pal::Border, 1.4f, false);
    if (accNameIn.empty()) ui.Text("Nome account (es. Marco)", nf.x + 12, nf.y + 10, 15, Pal::Dim);
    else ui.Text(accNameIn.c_str(), nf.x + 12, nf.y + 10, 15, Pal::Text, true);
    if (ui.Click(nf)) {
#ifdef __ANDROID__
        nativeTarget = 8; OpenNativeInputDialog("Nome nuovo account", accNameIn);
#else
        accFocus = 1;
#endif
    }
    Rectangle pf = { box.x + 18, box.y + 92, box.width - 36, 40 };
    ui.Panel(pf, 4, Pal::PanelHi, accFocus == 2 ? Pal::Cyan : Pal::Border, 1.4f, false);
    if (accPinIn.empty()) ui.Text("PIN / Password (opzionale)", pf.x + 12, pf.y + 10, 15, Pal::Dim);
    else ui.Text(std::string(accPinIn.size(), '*').c_str(), pf.x + 12, pf.y + 10, 15, Pal::Text);
    if (ui.Click(pf)) {
#ifdef __ANDROID__
        nativeTarget = 9; OpenNativeInputDialog("PIN opzionale", accPinIn);
#else
        accFocus = 2;
#endif
    }
    if (!accErr.empty()) ui.Text(accErr.c_str(), box.x + 18, box.y + 138, 13, Pal::Red, true);
    if (ui.Button({ box.x + 18, box.y + 162, box.width - 36, 44 }, "CREA E ACCEDI", Pal::Cyan, Color{ 4, 14, 18, 255 }, 16)) CreateAccount(accNameIn, accPinIn);

    ui.Text("BACKUP COMPLETO (TUTTE LE PALLE)", box.x + 18, box.y + 232, 13.5f, Pal::Gold, true);
    ui.Wrap("Copia o ripristina un codice PALLA-ACC v1 con tutte le tue palle custom e Python 3 per non perderle mai!", box.x + 18, box.y + 256, box.width - 36, 12.5f, Pal::Muted);
    if (ui.Button({ box.x + 18, box.y + 310, box.width - 36, 42 }, "ESPORTA BACKUP NEGLI APPUNTI", Pal::PanelHi, Pal::Gold, 13.5f)) ExportAccountBackup();
    if (ui.Button({ box.x + 18, box.y + 360, box.width - 36, 42 }, "IMPORTA BACKUP DA APPUNTI", Pal::PanelHi, Pal::Green, 13.5f)) ImportAccountBackup();

    // Colonna destra: Lista account salvati
    Rectangle rbox = { cx + lw + 16, 132, cw - lw - 16, H - 150 };
    ui.Panel(rbox, 4, Pal::Panel, Pal::Pink, 1.8f);
    ui.Text("ACCOUNT SALVATI", rbox.x + 18, rbox.y + 14, 15, Pal::Pink, true);
    for (size_t i = 0; i < accounts.size() && i < 6; i++) {
        float y = rbox.y + 46 + i * 56.0f;
        bool cur = (accounts[i].name == activeAccount);
        Rectangle row = { rbox.x + 14, y, rbox.width - 28, 48 };
        ui.Panel(row, 4, cur ? Mix(Pal::PanelHi, Pal::Pink, 0.22f) : Pal::PanelHi, cur ? Pal::Pink : Pal::Border, 1.3f, false);
        ui.Text(accounts[i].name.c_str(), row.x + 14, row.y + 13, 17, cur ? Pal::Pink : Pal::Text, true);
        if (cur) ui.Pill({ row.x + row.width - 88, row.y + 13, 76, 22 }, "ATTIVO", Pal::Pink, WHITE, 11);
        else {
            if (ui.Button({ row.x + row.width - 144, row.y + 8, 86, 32 }, "ACCEDI", Pal::Cyan, Color{ 4, 14, 18, 255 }, 13)) SwitchAccount(accounts[i].name);
            if (accounts[i].name != "Ospite" && ui.Button({ row.x + row.width - 50, row.y + 8, 40, 32 }, "X", { 120, 30, 48, 255 }, WHITE, 13)) DeleteAccount(accounts[i].name);
        }
    }
}

void PallaGame::ScreenAiChat() {
    aiUnseen = false;
    DrawRectangle(0, 0, (int)std::ceil(W), 60, { 4, 8, 14, 240 });
    DrawRectangle(0, 58, (int)std::ceil(W), 2, Pal::Cyan);
    if (ui.Button({ MX, 12, 108, 36 }, "INDIETRO", Pal::PanelHi, Pal::Text, 14)) { if (aiEditMode) state = GameState::EDIT; else Go(GameState::COLLECTION); return; }
    ui.GlitchText("AI_STUDIO", MX + 122, 16, 22, Pal::Cyan, globalTime);
    bool hasKey = !geminiApiKey.empty();
    if (ui.Button({ W - MX - 180, 12, 180, 36 }, hasKey ? "API KEY: OK" : "IMPOSTA KEY", hasKey ? Color{ 12, 92, 58, 255 } : Pal::Gold, hasKey ? WHITE : Color{ 20, 10, 0, 255 }, 13.5f)) { keyModal = true; modalKey = geminiApiKey; modalError.clear(); modalOffer = false; }
    static const char* mNm[4] = { "Gemini Lite", "Gemini Flash", "Locale 0ms", "Qwen 0.5B" };
    if (ui.Chip({ W - MX - 328, 14, 136, 32 }, mNm[aiMode % 4], aiMode >= 2 ? Pal::Green : Pal::Gold, true, 12.5f)) { aiMode = (aiMode + 1) % 4; AiSetMode(aiMode); WriteKey(); }
    if (ui.Chip({ W - MX - 434, 14, 96, 32 }, "TEST RETE", Pal::Cyan, false, 12)) { diagOpen = true; StartDiag(); }

    float rw = 310, gap = 14;
    Rectangle chat = { MX, 72, W - MX * 2 - rw - gap, H - 86 }, side = { W - MX - rw, 72, rw, H - 86 };
    ui.Panel(chat, 4, Pal::Panel, Pal::Border, 1.5f);
    Rectangle inp = { chat.x + 12, chat.y + chat.height - 62, chat.width - 134, 48 }, sendR = { inp.x + inp.width + 10, inp.y, 100, 48 };
    bool busy = AiBusyHere();
    ui.Panel(inp, 4, Pal::PanelHi, Pal::Border, 1.4f, false);
    if (chatInput.empty()) ui.Text("> Descrivi la palla...", inp.x + 14, inp.y + 14, 16, Pal::Dim);
    else ui.Text(ui.Fit(chatInput, inp.width - 24, 16).c_str(), inp.x + 14, inp.y + 14, 16, Pal::Text);
    if (ui.Click(inp) && !busy) { nativeTarget = 1; OpenNativeInputDialog("Cosa deve fare la palla?", chatInput); }
    if (busy) { if (ui.Button(sendR, "STOP", Pal::Red, WHITE, 16)) AiCancel(); }
    else if (ui.Button(sendR, "INVIA", Pal::Cyan, Color{ 4, 14, 18, 255 }, 16, chatInput.empty())) SendAiChatMessage();

    Rectangle area = { chat.x + 12, chat.y + 12, chat.width - 24, inp.y - 24 - chat.y };
    float y = area.y; ui.ScissorBegin(area);
    for (const auto& t : chatHistory) {
        std::string tx = t.shown.empty() ? t.text : t.shown;
        float bw = area.width * 0.84f, bh = ui.Wrap(tx, 0, 0, bw - 20, 14.5f, WHITE, false) + 20;
        Rectangle b = { t.isUser ? area.x + area.width - bw : area.x, y, bw, bh };
        ui.Panel(b, 4, t.isUser ? Color{ 16, 48, 86, 240 } : (t.isError ? Color{ 68, 16, 28, 240 } : Pal::PanelHi), t.isUser ? Pal::Blue : (t.isError ? Pal::Red : Pal::Border), 1.3f, false);
        ui.Wrap(tx, b.x + 10, b.y + 10, bw - 20, 14.5f, t.isError ? Color{ 255, 175, 185, 255 } : Pal::Text, true);
        y += bh + 8;
    }
    if (busy) ui.Text(("AI in corso... " + std::to_string((int)aiBusyTime) + "s").c_str(), area.x + 8, y + 6, 15, Pal::Cyan, true);
    ui.ScissorEnd();

    ui.Panel(side, 4, Pal::Panel, Pal::Border, 1.5f);
    Rectangle pv = { side.x + 12, side.y + 12, side.width - 24, (side.width - 24) * 0.72f };
    DrawSprite(previewTex, pv);
    float sy = pv.y + pv.height + 12;
    ui.TextC(ui.Fit(draftCustom.name, side.width - 24, 19, true).c_str(), side.x + side.width * 0.5f, sy + 8, 19, Pal::Text, true);
    StatBars(&draftCustom, { side.x + 16, sy + 30, side.width - 32, 92 });
    bool has = !draftCustom.scriptRules.empty() || !draftCustom.pyCode.empty();
    float btop = side.y + side.height - 110;
    if (ui.Button({ side.x + 14, btop, side.width - 28, 44 }, "PROVA", { 12, 96, 62, 255 }, WHITE, 16, !has || busy)) StartTraining(draftCustom, GameState::AI_CHAT);
    if (ui.Button({ side.x + 14, btop + 52, side.width - 28, 44 }, aiEditMode ? "APPLICA E SALVA" : "SALVA PALLA", Pal::Cyan, Color{ 4, 14, 18, 255 }, 16, !has || busy)) { if (aiEditMode) { ApplyAiDraftToEditor(); SaveEdit(); } else SaveCustomBall(false); }
}

void PallaGame::ScreenDraft() {
    Hud();
    ui.GlitchTextC(mode == GameMode::MODE_SURVIVAL ? "SHOWDOWN - SCEGLI BRAWLER" : "SCEGLI LA TUA PALLA", W * 0.5f, 82, 22, Pal::Cyan, globalTime);
    float cy = 108;
    if (mode != GameMode::MODE_SURVIVAL && !roundEnemies.empty() && roundEnemies[0].first) {
        const BallDef* ed = roundEnemies[0].first;
        Rectangle ep = { W * 0.5f - 300, cy, 600, 74 }; ui.Panel(ep, 4, Pal::Panel, Pal::Pink, 1.6f);
        const RenderTexture2D* ert = GetSprite(ed); if (ert) DrawSprite(*ert, { ep.x + 8, ep.y + 4, 66, 66 });
        ui.Text(("VS: " + ed->name).c_str(), ep.x + 86, ep.y + 10, 18, Pal::Pink, true);
        ui.Wrap(ed->desc, ep.x + 86, ep.y + 34, ep.width - 100, 12.5f, Pal::Muted, true, false, 1);
        cy += 86;
    }
    auto pick = [&](const BallDef* b) {
        SND(SFX_CLICK);
        if (mode == GameMode::MODE_FUSION && !pickingSecondFusion) { selectedPrimary = b; pickingSecondFusion = true; RollDraftThree(); return; }
        if (mode == GameMode::MODE_FUSION) { selectedSecondary = b; BeginAimPhase(); return; }
        selectedPrimary = b; BeginAimPhase();
    };
    if (opt.freePick || mode == GameMode::MODE_SURVIVAL) {
        Rectangle area = { MX, cy, W - MX * 2, H - cy - 16 };
        std::vector<const BallDef*> list; for (const auto& b : GetBallCatalog()) if (!b.deleted) list.push_back(&b);
        int cols = std::max(4, (int)((area.width + 12) / 195.0f)); float gap = 12, cw = (area.width - gap * (cols - 1)) / cols, ch = 198;
        int rows = ((int)list.size() + cols - 1) / cols; float maxS = std::max(0.0f, rows * (ch + gap) - area.height);
        if (ui.enabled && ui.Inside(area, ui.in.pos)) collScroll -= ui.in.wheel * 60.0f;
        if (ui.enabled && ui.in.down && ui.Inside(area, ui.in.pressPos)) collScroll -= ui.in.dragDy;
        collScroll = std::max(0.0f, std::min(maxS, collScroll));
        ui.ScissorBegin(area);
        for (size_t i = 0; i < list.size(); i++) {
            Rectangle r = { area.x + (i % cols) * (cw + gap), area.y + (i / cols) * (ch + gap) - collScroll, cw, ch };
            if (r.y > area.y + area.height || r.y + r.height < area.y) continue;
            BallCard(list[i], r, ui.Held(r), false);
            if (ui.Click(r) && ui.Inside(area, ui.in.pos)) { pick(list[i]); break; }
        }
        ui.ScissorEnd(); return;
    }
    float cw = std::min(290.0f, (W - MX * 2 - 40) / 3.0f), gap = 20, sx = W * 0.5f - (cw * 3 + gap * 2) * 0.5f, ch = std::min(285.0f, H - cy - 82.0f);
    for (size_t i = 0; i < draftChoices.size(); i++) {
        Rectangle r = { sx + i * (cw + gap), cy, cw, ch }; BallCard(draftChoices[i], r, ui.Held(r), true);
        if (ui.Click(r)) { pick(draftChoices[i]); return; }
    }
    if (ui.Button({ W * 0.5f - 230, cy + ch + 14, 210, 48 }, "CAMBIA 3", Pal::PanelHi, Pal::Text, 16)) { RollDraftThree(); SND(SFX_CLICK); }
    if (ui.Button({ W * 0.5f + 20, cy + ch + 14, 210, 48 }, "LOBBY", Pal::PanelHi, Pal::Text, 16)) Go(GameState::LOBBY);
}

void PallaGame::ScreenAim() {
    RenderArenaOverlay(activeMatch, curCam, ui); Hud();
    ui.Panel({ W * 0.5f - 210, 68, 420, 52 }, 4, Pal::Panel, Pal::Cyan, 1.5f, false);
    ui.TextC("TRASCINA PER MIRARE", W * 0.5f, 94, 18, Pal::Cyan, true);
    if (ui.Button({ W - MX - 220, H - 86, 220, 64 }, "LANCIA!", Pal::Cyan, Color{ 4, 14, 18, 255 }, 26)) LaunchRound();
}

void PallaGame::ScreenArena() {
    RenderArenaOverlay(activeMatch, curCam, ui);
    if (training) {
        TrainHud();
        if (ui.Button({ W - MX - 170, H - 178, 170, 44 }, "IMPOSTAZIONI", Pal::PanelHi, Pal::Gold, 14)) trainSettings = true;
        if (ui.Button({ W - MX - 170, H - 126, 170, 44 }, "RIAVVIA", Pal::PanelHi, Pal::Text, 14)) StartTrainRound();
        if (ui.Button({ W - MX - 170, H - 74, 170, 44 }, "ESCI PROVA", { 120, 24, 44, 255 }, WHITE, 14)) ExitTraining();
        return;
    }
    if (activeMatch.showdown) {
        ShowdownHud();
        if (joyActive) { DrawCircleV(joyCenter, 46, A(Pal::Cyan, 0.25f)); DrawRing(joyCenter, 44, 48, 0, 360, 28, Pal::Cyan); DrawCircleV(ui.in.pos, 18, Pal::Cyan); }
        else { DrawRing({ MX + 72, H - 110 }, 38, 42, 0, 360, 28, A(WHITE, 0.3f)); ui.TextC("MUOVI", MX + 72, H - 110, 12, A(WHITE, 0.55f), true); }
        ui.Button({ W - 166.0f, H - 180.0f, 134.0f, 134.0f }, "ATTACCA!", Pal::Pink, WHITE, 18);
        if (ui.Button({ MX, 14, 118, 36 }, "ESCI", { 110, 24, 44, 230 }, WHITE, 13)) Go(GameState::LOBBY);
        return;
    }
    Hud();
    if (state == GameState::ARENA) {
        char spB[24]; std::snprintf(spB, sizeof(spB), "VEL x%d", simSpeed);
        if (ui.Button({ W - MX - 166, H - 120, 166, 44 }, spB, simSpeed > 1 ? Pal::Gold : Pal::PanelHi, simSpeed > 1 ? Color{ 16, 10, 0, 255 } : Pal::Text, 15)) simSpeed = (simSpeed == 1) ? 2 : (simSpeed == 2 ? 4 : 1);
        if (ui.Button({ W - MX - 166, H - 68, 166, 44 }, "ABBANDONA", { 120, 24, 44, 255 }, WHITE, 14)) Go(GameState::LOBBY);
    } else {
        DrawRectangle(0, (int)(H * 0.5f - 54), (int)std::ceil(W), 108, { 4, 6, 12, 210 });
        ui.GlitchTextC(lastRoundWinner == 0 ? "ROUND VINTO!" : "ROUND PERSO", W * 0.5f, H * 0.5f, 44, lastRoundWinner == 0 ? Pal::Green : Pal::Pink, globalTime);
    }
}

void PallaGame::ScreenUpgrade() {
    static const char* uN[4] = { "+25 HP MAX", "+2 DANNO", "+12% VEL", "+3 REGEN" };
    Hud(); ui.GlitchTextC("POTENZIAMENTO", W * 0.5f, 106, 30, Pal::Gold, globalTime);
    float uw = 240, gap = 20, sx = W * 0.5f - (uw * 3 + gap * 2) * 0.5f;
    for (int i = 0; i < 3; i++) {
        int o = upgOptions[i]; Rectangle r = { sx + i * (uw + gap), 186, uw, 200 };
        ui.Panel(r, 4, Pal::Panel, Pal::Gold, 2.0f);
        ui.TextC(uN[o], r.x + uw * 0.5f, r.y + 100, 24, Pal::Gold, true);
        if (ui.Click(r)) { if (o == 0) upgHp += 25; else if (o == 1) upgDmg += 2; else if (o == 2) upgSpd += 0.12f; else upgRegen += 3.0f; PrepareNextRound(); return; }
    }
}

void PallaGame::ScreenResult() {
    if (training) {
        Rectangle r = { W * 0.5f - 280, H * 0.5f - 170, 560, 340 }; ui.Panel(r, 4, Pal::Panel, Pal::Green, 2.2f);
        ui.GlitchTextC("PROVA FINITA", W * 0.5f, r.y + 44, 34, Pal::Green, globalTime);
        for (int i = 0; i < 3; i++) { char b[64]; std::snprintf(b, sizeof(b), "R%d:  %d dmg in %.1fs", i + 1, trainStats[i].dmg, trainStats[i].time); ui.TextC(b, W * 0.5f, r.y + 115 + i * 36.0f, 18, Pal::Text, true); }
        if (ui.Button({ r.x + 30, r.y + r.height - 68, 220, 48 }, "RIFAI", Pal::Green, Color{ 4, 14, 10, 255 }, 18)) StartTraining(trainBall, trainReturn);
        if (ui.Button({ r.x + r.width - 250, r.y + r.height - 68, 220, 48 }, "ESCI", Pal::PanelHi, Pal::Text, 18)) ExitTraining();
        return;
    }
    Rectangle r = { W * 0.5f - 280, H * 0.5f - 180, 560, 360 };
    Color c = resultInfo.won ? Pal::Green : Pal::Pink;
    ui.Panel(r, 4, Pal::Panel, c, 2.4f);
    if (mode == GameMode::MODE_SURVIVAL) {
        char rb[40]; std::snprintf(rb, sizeof(rb), "POSIZIONE #%d / 10", resultInfo.rank);
        ui.GlitchTextC(rb, W * 0.5f, r.y + 62, 42, c, globalTime);
        char cb[48]; std::snprintf(cb, sizeof(cb), "Cubi raccolti: %d   |   +%d XP", showdownCubes, resultInfo.xp);
        ui.TextC(cb, W * 0.5f, r.y + 132, 18, Pal::Gold, true);
    } else {
        ui.GlitchTextC(resultInfo.won ? "VITTORIA!" : "SCONFITTA", W * 0.5f, r.y + 68, 48, c, globalTime);
        char xb[48]; std::snprintf(xb, sizeof(xb), "+%d XP   |   Vittorie: %d", resultInfo.xp, save.wins);
        ui.TextC(xb, W * 0.5f, r.y + 140, 18, Pal::Gold, true);
    }
    if (ui.Button({ r.x + 36, r.y + r.height - 86, 232, 56 }, "RIGIOCA", Pal::Cyan, Color{ 4, 14, 18, 255 }, 22)) StartNewMatch();
    if (ui.Button({ r.x + r.width - 268, r.y + r.height - 86, 232, 56 }, "LOBBY", Pal::PanelHi, Pal::Text, 22)) Go(GameState::LOBBY);
}

void PallaGame::ScreenSettings() {
    DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 5, 5, 8, 210 });
    TopBar(); Rail();
    float cx = MX + 178.0f, cw = W - cx - MX;
    Rectangle r = { cx, 72, cw, H - 86 }; ui.Panel(r, 4, Pal::Panel, Pal::Border, 1.6f);
    float x = r.x + 26, w = r.width - 52, y = r.y + 20; bool ch = false;
    float v = StatRow(950, "VOLUME AUDIO & MUSICA", opt.volume * 100.0f, 0, 100, 0, 100, 5, "%.0f", Pal::Cyan, { x, y, w - 130, 58 }, true, &ch);
    if (ch) { opt.volume = v / 100.0f; ApplySettings(); WriteSettings(); }
    if (ui.Button({ x + w - 118, y + 14, 118, 36 }, soundOn ? "AUDIO ON" : "AUDIO OFF", soundOn ? Color{ 12, 92, 58, 255 } : Pal::PanelHi, Pal::Text, 13)) { soundOn = !soundOn; WriteSettings(); }
    y += 70; ui.Text("PALETTE ARCADE (MUSIC ENGINE)", x, y, 12, Pal::Muted, true);
    for (int i = 0; i < 6; i++) if (ui.Chip({ x + i * ((w - 25) / 6.0f + 5), y + 18, (w - 25) / 6.0f, 34 }, Pal::ThemeName(i), Pal::Cyan, opt.theme == i, 12.5f)) { opt.theme = i; ApplySettings(); WriteSettings(); }
    y += 68; ui.Text("FLUIDITÀ (FPS)", x, y, 12, Pal::Muted, true);
    static const int fv[3] = { 30, 60, 120 }; static const char* fn[3] = { "30", "60", "120 (A36)" };
    for (int i = 0; i < 3; i++) if (ui.Chip({ x + i * ((w - 16) / 3.0f + 8), y + 18, (w - 16) / 3.0f, 34 }, fn[i], Pal::Green, opt.fps == fv[i], 13.5f)) { opt.fps = fv[i]; ApplySettings(); WriteSettings(); }
    y += 68;
    if (ui.Button({ x, y, w / 2 - 6, 40 }, opt.killcam ? "Rallenty KO: SÌ" : "Rallenty KO: NO", opt.killcam ? Color{ 12, 92, 58, 255 } : Pal::PanelHi, Pal::Text, 14)) { opt.killcam = !opt.killcam; WriteSettings(); }
    if (ui.Button({ x + w / 2 + 6, y, w / 2 - 6, 40 }, opt.vibration ? "Vibrazione: SÌ" : "Vibrazione: NO", opt.vibration ? Color{ 12, 92, 58, 255 } : Pal::PanelHi, Pal::Text, 14)) { opt.vibration = !opt.vibration; WriteSettings(); }
    y += 48;
    if (ui.Button({ x, y, w / 2 - 6, 40 }, opt.musicOn ? "Musica: SÌ" : "Musica: NO", opt.musicOn ? Color{ 12, 92, 58, 255 } : Pal::PanelHi, Pal::Text, 14)) { opt.musicOn = !opt.musicOn; WriteSettings(); }
    if (ui.Button({ x + w / 2 + 6, y, w / 2 - 6, 40 }, opt.freePick ? "Scelta palla: Scegli tu" : "Scelta palla: 3 casuali", opt.freePick ? Pal::Blue : Pal::PanelHi, Pal::Text, 14)) { opt.freePick = !opt.freePick; WriteSettings(); }
    y += 48;
    if (ui.Button({ x, y, w, 40 }, opt.skipAim ? "Fase di mira: SALTATA" : "Fase di mira: ATTIVA (4s)", opt.skipAim ? Color{ 12, 92, 58, 255 } : Pal::PanelHi, Pal::Text, 14)) { opt.skipAim = !opt.skipAim; WriteSettings(); }
}