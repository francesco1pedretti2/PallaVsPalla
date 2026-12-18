#include "game.hpp"
#include "render.hpp"
#include "ui_helpers.hpp"
#include "py_vm.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>

void PallaGame::OpenEditor(BallDef* b) {
    editTarget = b; editDraft = *b; editBuiltin = !b->isCustom; editFocus = 0; aiEditMode = false; editScroll = 0; editTab = 0; editRated = false; state = GameState::EDIT; SND(SFX_CLICK);
}
void PallaGame::OpenEditorForNew() {
    editTarget = nullptr; editBuiltin = false;
    editDraft = BallDef{}; editDraft.name = "Nuova Palla"; editDraft.rarity = Rarity::Epico;
    editDraft.color = { 56, 189, 248, 255 }; editDraft.hp = 100; editDraft.dmg = 8;
    editDraft.speedMult = 1.0f; editDraft.baseRadius = 1.15f; editDraft.visualStyle = "none";
    editDraft.isCustom = true; editDraft.desc = "Palla creata senza AI nell'editor.";
    editFocus = 0; aiEditMode = false; editScroll = 0; editTab = 0; editRated = false;
    state = GameState::EDIT; SND(SFX_CLICK);
}
void PallaGame::SaveEdit() {
    editDraft.power = 1.0f;
    if (!editTarget) {
        BallDef b = editDraft; b.isCustom = true; b.deleted = false; b.id = NewCustomId();
        ApplyDraftTo(b, editDraft);
        if (b.desc.empty()) b.desc = "Creata nell'editor (" + std::to_string(b.scriptRules.size()) + " regole)";
        GetBallCatalog().push_back(b); save.customIds.push_back(b.id);
        WriteCustomBalls(); WriteSave();
        spriteQueue.push_back(&GetBallCatalog().back());
        SetToast("Palla \"" + b.name + "\" creata e salvata!");
        aiEditMode = false; state = GameState::COLLECTION; collScroll = 1e6f; SND(SFX_WIN);
        return;
    }
    ApplyDraftTo(*editTarget, editDraft);
    if (editBuiltin) { editedIds.insert(editTarget->id); WriteEdits(); } else WriteCustomBalls();
    spriteRefresh.push_back(editTarget); SetToast("Palla \"" + editTarget->name + "\" aggiornata!");
    aiEditMode = false; state = GameState::COLLECTION; SND(SFX_WIN);
}
void PallaGame::ResetEdit() {
    if (!editTarget || !editBuiltin) return;
    auto it = originals.find(editTarget->id); if (it == originals.end()) return;
    *editTarget = it->second; editedIds.erase(editTarget->id); WriteEdits();
    spriteRefresh.push_back(editTarget); SetToast("Palla ripristinata all'originale"); state = GameState::COLLECTION; SND(SFX_CLICK);
}
void PallaGame::OpenAiForEdit() {
    if (aiEditMode && aiEditTarget == editTarget && (AiBusyHere() || aiUnseen)) { aiUnseen = false; state = GameState::AI_CHAT; SND(SFX_CLICK); return; }
    aiEditTarget = editTarget;
    draftCustom = editDraft; draftCustom.isCustom = true; draftCustom.customPrompt = ScriptText(editDraft);
    chatHistory.clear(); ChatTurn g; g.isUser = false;
    g.text = "Stai modificando \"" + editDraft.name + "\". Dimmi cosa vuoi cambiare (statistiche, colori, abilità o regole nuove).";
    chatHistory.push_back(g); chatInput.clear(); chatStick = true; nativeTarget = 0; aiEditMode = true; aiJobId++; aiRetried = false; liveActive = false; if (aiBusy.load()) AiCancel(); Warmup(); state = GameState::AI_CHAT; SND(SFX_CLICK);
    if (geminiApiKey.empty() && aiMode < 2) { keyModal = true; modalKey.clear(); modalError.clear(); modalOffer = false; }
}
void PallaGame::ApplyAiDraftToEditor() {
    editDraft.name = draftCustom.name; editDraft.rarity = draftCustom.rarity; editDraft.color = draftCustom.color; editDraft.hp = draftCustom.hp; editDraft.dmg = draftCustom.dmg;
    editDraft.speedMult = draftCustom.speedMult; editDraft.baseRadius = draftCustom.baseRadius; editDraft.visualStyle = draftCustom.visualStyle;
    editDraft.desc = draftCustom.desc; editDraft.scriptRules = draftCustom.scriptRules;
    editDraft.regen = draftCustom.regen; editDraft.shield = draftCustom.shield; editDraft.reflect = draftCustom.reflect; editDraft.lifesteal = draftCustom.lifesteal;
    editDraft.accentColor = draftCustom.accentColor; editDraft.pattern = draftCustom.pattern; editDraft.trailStyle = draftCustom.trailStyle; editDraft.contactMode = draftCustom.contactMode;
    aiEditMode = false; state = GameState::EDIT; SND(SFX_CLICK);
}

void PallaGame::ScreenEdit() {
    const InputState& in = ui.in; bool fieldClicked = false;
    DrawRectangle(0, 0, (int)std::ceil(W), 58, { 8, 12, 24, 235 }); DrawRectangle(0, 57, (int)std::ceil(W), 1, { 255, 255, 255, 26 });
    if (ui.Button({ 14, 9, 118, 40 }, "Annulla", Pal::PanelHi, Pal::Text, 16)) { Go(GameState::COLLECTION); return; }
    ui.Text("MODIFICA PALLA", 148, 9, 26, Pal::Text, true);
    ui.Text("Ogni statistica, stile e regola è modificabile al 100% senza limiti segreti.", 150, 36, 12.5f, Pal::Muted);

    float lx = 14, lw = 330; Rectangle pv = { lx, 68, lw, lw * 0.75f };
    DrawRectangleRounded(pv, 0.06f, 10, { 14, 20, 38, 255 }); DrawSprite(previewTex, pv); DrawRectangleRoundedLinesEx(pv, 0.06f, 10, 1.5f, A(RarityColor(editDraft.rarity), 0.85f));
    float y = pv.y + pv.height + 10; bool blink = ((int)(globalTime * 2.0f) & 1) == 0;
    ui.Text("NOME", lx + 2, y, 12, Pal::Muted, true);
    Rectangle nf = { lx, y + 16, lw, 40 };
    ui.Panel(nf, 12, { 22, 30, 54, 255 }, editFocus == 1 ? Pal::Cyan : Pal::Border, 1.5f, false);
    { std::string nm = ui.Fit(editDraft.name, lw - 28, 18, true); ui.Text(nm.c_str(), nf.x + 14, nf.y + 9, 18, Pal::Text, true);
      if (editFocus == 1 && blink) DrawRectangle((int)(nf.x + 15 + ui.Measure(nm.c_str(), 18, true).x), (int)(nf.y + 8), 2, 24, Pal::Cyan); }
    if (ui.Click(nf)) { fieldClicked = true;
#ifdef __ANDROID__
        nativeTarget = 3; OpenNativeInputDialog("Nome della palla", editDraft.name);
#else
        editFocus = 1;
#endif
    }
    y = nf.y + nf.height + 10; ui.Text("RARITÀ", lx + 2, y, 12, Pal::Muted, true);
    float cw3 = (lw - 16) / 3.0f;
    for (int i = 0; i < 6; i++) {
        Rectangle cr = { lx + (i % 3) * (cw3 + 8), y + 16 + (i / 3) * 34.0f, cw3, 28 };
        if (ui.Chip(cr, RarityName((Rarity)i), RarityColor((Rarity)i), (int)editDraft.rarity == i, 12.5f)) editDraft.rarity = (Rarity)i;
    }
    if (editBuiltin && editedIds.count(editTarget ? editTarget->id : "")) ui.Text("Modificata rispetto all'originale", lx + 2, y + 90, 12.5f, Pal::Gold, true);
    { float by2 = y + 108; int nbtn = editBuiltin ? 2 : 3; float bw = (lw - 8.0f * (nbtn - 1)) / nbtn;
      if (ui.Button({ lx, by2, bw, 28 }, "Duplica", Pal::PanelHi, Pal::Text, 12.5f)) { DuplicateBall(editDraft); return; }
      if (ui.Button({ lx + bw + 8, by2, bw, 28 }, "Condividi", Pal::PanelHi, Pal::Text, 12.5f)) ShareBall(editDraft);
      if (nbtn == 3) { bool arm = delConfirm > 0.0f;
          if (ui.Button({ lx + (bw + 8) * 2, by2, bw, 28 }, arm ? "Sicuro?" : "Elimina", arm ? Color{ 190, 40, 60, 255 } : Color{ 110, 36, 50, 255 }, Pal::Text, 12.5f)) {
              if (arm) { DeleteBall(editTarget); return; } delConfirm = 3.0f; } } }

    float rx = 358, rw = W - rx - 14, by = H - 56.0f;
    { static const char* tabs[3] = { "STATISTICHE", "ASPETTO 3D", "ABILITÀ / CODICE" }; float tw = (rw - 16) / 3.0f;
      for (int i = 0; i < 3; i++) if (ui.Chip({ rx + i * (tw + 8), 66, tw, 32 }, tabs[i], i == 0 ? Pal::Red : (i == 1 ? Pal::Purple : Pal::Cyan), editTab == i, 13.5f)) editTab = i; }
    float top = 112.0f;

    if (editTab == 0) {
        float colW = (rw - 20) / 2.0f, rowH = 62.0f;
        auto stat = [&](int id, const char* label, float v, float hmin, float hmax, float smin, float smax, float step, const char* fmt, Color c, Rectangle r, bool isInt, float& out) -> bool {
            bool ch = false; out = StatRow(id, label, v, hmin, hmax, smin, smax, step, fmt, c, r, isInt, &ch); return ch;
        };
        float v;
        if (stat(1, "VITA (HP)", (float)editDraft.hp, 50, 2000, 50, 500, 5, "%.0f", Pal::Red, { rx, top, colW, rowH }, true, v)) editDraft.hp = (int)v;
        if (stat(2, "DANNO BASE / CONTATTO", (float)editDraft.dmg, 0, 500, 0, 100, 1, "%.0f", Pal::Orange, { rx + colW + 20, top, colW, rowH }, true, v)) editDraft.dmg = (int)v;
        if (stat(3, "VELOCITÀ", editDraft.speedMult, 0.2f, 5.0f, 0.2f, 3.5f, 0.05f, "%.2f", Pal::Cyan, { rx, top + rowH, colW, rowH }, false, v)) editDraft.speedMult = v;
        if (stat(4, "TAGLIA", editDraft.baseRadius, 0.3f, 3.5f, 0.4f, 2.5f, 0.05f, "%.2f", Pal::Green, { rx + colW + 20, top + rowH, colW, rowH }, false, v)) editDraft.baseRadius = v;
        if (stat(5, "RIGENERAZIONE (HP/s)", editDraft.regen, 0, 200, 0, 50, 1, "%.0f", { 52, 211, 153, 255 }, { rx, top + rowH * 2, colW, rowH }, true, v)) editDraft.regen = v;
        if (stat(6, "SCUDO INIZIALE", (float)editDraft.shield, 0, 5000, 0, 800, 10, "%.0f", { 56, 189, 248, 255 }, { rx + colW + 20, top + rowH * 2, colW, rowH }, true, v)) editDraft.shield = (int)v;
        if (stat(7, "RIFLESSO DEL DANNO", (float)editDraft.reflect, 0, 500, 0, 100, 1, "%.0f", { 250, 204, 21, 255 }, { rx, top + rowH * 3, colW, rowH }, true, v)) editDraft.reflect = (int)v;
        if (stat(8, "FURTO DI VITA (%)", editDraft.lifesteal, 0, 200, 0, 100, 5, "%.0f", { 244, 114, 182, 255 }, { rx + colW + 20, top + rowH * 3, colW, rowH }, true, v)) editDraft.lifesteal = v;
        { static const char* cmN[3] = { "Contatto: AUTO", "Contatto: SEMPRE SÌ", "Contatto: NO (0 dmg)" };
          if (ui.Chip({ rx, top + rowH * 4 + 4, 240, 30 }, cmN[editDraft.contactMode % 3], Pal::Orange, editDraft.contactMode == 1, 13)) editDraft.contactMode = (editDraft.contactMode + 1) % 3;
          ui.Text("Imposta 'SEMPRE SÌ' o 'NO' per forzare il danno a contatto.", rx + 252, top + rowH * 4 + 11, 12.5f, Pal::Dim); }
        { float ey = top + rowH * 4 + 54; bool running = rateRunning.load() && rateKind.load() == 2;
          if (running) {
              ui.Bar({ rx, ey + 12, rw - 130, 14 }, (float)rateDone.load() / (float)std::max(1, rateTotal.load()), Pal::Cyan, { 36, 44, 70, 255 });
              char pb[40]; std::snprintf(pb, sizeof(pb), "Valuto la palla... %d/%d", rateDone.load(), rateTotal.load()); ui.Text(pb, rx, ey + 32, 13, Pal::Muted);
              if (ui.Button({ rx + rw - 120, ey, 120, 38 }, "STOP", { 170, 40, 60, 255 }, WHITE, 15)) rateCancel.store(true);
          } else {
              if (ui.Button({ rx, ey, 240, 40 }, editRated ? "RIVALUTA POTENZA" : "VALUTA POTENZA", { 60, 60, 150, 255 }, WHITE, 15)) StartEditRate();
              if (editRated) {
                  char tl = TierLetter(editWinrate); Rarity sug = SuggestRarity(editWinrate);
                  char rb[160]; std::snprintf(rb, sizeof(rb), "Vince il %d%%  -  Livello %c  -  Rarità suggerita: %s", (int)std::floor(editWinrate * 100.0f + 0.5f), tl, RarityName(sug));
                  ui.Text(ui.Fit(rb, rw - 4, 14, true).c_str(), rx, ey + 48, 14, TierColor(tl), true);
                  if (sug != editDraft.rarity && ui.Button({ rx + 252, ey, 240, 40 }, "APPLICA RARITÀ SUGGERITA", Pal::PanelHi, Pal::Gold, 13.5f)) editDraft.rarity = sug;
              }
          }
        }
    } else if (editTab == 1) {
        static const Color sw[12] = { { 239, 68, 68, 255 }, { 249, 115, 22, 255 }, { 250, 204, 21, 255 }, { 132, 204, 22, 255 }, { 34, 197, 94, 255 }, { 20, 184, 166, 255 },
                                      { 34, 211, 238, 255 }, { 59, 130, 246, 255 }, { 99, 102, 241, 255 }, { 168, 85, 247, 255 }, { 236, 72, 153, 255 }, { 226, 232, 240, 255 } };
        float halfW = (rw - 16) * 0.5f, sws = std::min(26.0f, (halfW - 11 * 4.0f) / 12.0f);
        ui.Text("COLORE PRINCIPALE", rx, top, 11.5f, Pal::Cyan, true);
        ui.Text("COLORE ACCENTO / MOTIVO", rx + halfW + 16, top, 11.5f, Pal::Gold, true);
        for (int i = 0; i < 12; i++) {
            Rectangle sr = { rx + i * (sws + 4), top + 16, sws, sws }; DrawRectangleRounded(sr, 0.35f, 6, sw[i]);
            if (editDraft.color.r == sw[i].r && editDraft.color.g == sw[i].g && editDraft.color.b == sw[i].b) DrawRectangleRoundedLinesEx({ sr.x - 2, sr.y - 2, sr.width + 4, sr.height + 4 }, 0.35f, 6, 2, WHITE);
            if (ui.Click(sr)) editDraft.color = sw[i];
            Rectangle ar = { rx + halfW + 16 + i * (sws + 4), top + 16, sws, sws }; DrawRectangleRounded(ar, 0.35f, 6, sw[i]);
            if (editDraft.accentColor.r == sw[i].r && editDraft.accentColor.g == sw[i].g && editDraft.accentColor.b == sw[i].b) DrawRectangleRoundedLinesEx({ ar.x - 2, ar.y - 2, ar.width + 4, ar.height + 4 }, 0.35f, 6, 2, WHITE);
            if (ui.Click(ar)) editDraft.accentColor = sw[i];
        }
        float py2 = top + 16 + sws + 10;
        ui.Text("MOTIVO 3D", rx, py2, 11.5f, Pal::Cyan, true);
        static const char* patN[5] = { "Normale", "Anello", "Nucleo", "Cristalli", "Metallo" };
        float pw5 = (rw - 24) / 5.0f;
        for (int i = 0; i < 5; i++) if (ui.Chip({ rx + i * (pw5 + 6), py2 + 16, pw5, 26 }, patN[i], Pal::Gold, editDraft.pattern == i, 12)) editDraft.pattern = i;
        float ty3 = py2 + 48;
        ui.Text("SCIA IN VOLO", rx, ty3, 11.5f, Pal::Cyan, true);
        static const char* trN[6] = { "Normale", "Fuoco", "Ghiaccio", "Arcobaleno", "Fulmine", "Vuoto" };
        float tw6 = (rw - 25) / 6.0f;
        for (int i = 0; i < 6; i++) if (ui.Chip({ rx + i * (tw6 + 5), ty3 + 16, tw6, 26 }, trN[i], Pal::Pink, editDraft.trailStyle == i, 11.5f)) editDraft.trailStyle = i;
        float sy = ty3 + 48;
        ui.Text("STILE ARMA / ACCESSORIO 3D (16)", rx, sy, 11.5f, Pal::Cyan, true);
        static const char* styId[16] = { "none", "blade", "axe", "spear", "mg", "orbit", "cactus", "lightwing", "shackles", "zone", "crown", "halo", "horns", "shield_ring", "saw", "staff" };
        static const char* styNm[16] = { "Nessuna", "Lame", "Ascia", "Lancia", "Mitra", "Orbite", "Cactus", "Ali", "Catene", "Zona", "Corona", "Aureola", "Corna", "Scudi", "Sega", "Scettro" };
        float sw8 = (rw - 7 * 5.0f) / 8.0f;
        for (int i = 0; i < 16; i++) { Rectangle cr = { rx + (i % 8) * (sw8 + 5), sy + 16 + (i / 8) * 30.0f, sw8, 25 }; if (ui.Chip(cr, styNm[i], Pal::Purple, editDraft.visualStyle == styId[i], 11.5f)) editDraft.visualStyle = styId[i]; }
        float dy2 = sy + 16 + 64; ui.Text("DESCRIZIONE", rx, dy2, 11.5f, Pal::Cyan, true);
        Rectangle df = { rx, dy2 + 16, rw, 38 };
        ui.Panel(df, 12, { 22, 30, 54, 255 }, editFocus == 2 ? Pal::Cyan : Pal::Border, 1.5f, false);
        { std::string ds = ui.Fit(editDraft.desc, rw - 28, 15); if (editDraft.desc.empty()) ui.Text("Cosa fa questa palla?", df.x + 14, df.y + 10, 15, Pal::Dim); else ui.Text(ds.c_str(), df.x + 14, df.y + 10, 15, Pal::Text);
          if (editFocus == 2 && blink) DrawRectangle((int)(df.x + 15 + (editDraft.desc.empty() ? 0.0f : ui.Measure(ds.c_str(), 15).x)), (int)(df.y + 8), 2, 22, Pal::Cyan); }
        if (ui.Click(df)) { fieldClicked = true;
#ifdef __ANDROID__
            nativeTarget = 4; OpenNativeInputDialog("Descrizione", editDraft.desc);
#else
            editFocus = 2;
#endif
        }
    } else {
        char rt[40]; std::snprintf(rt, sizeof(rt), "ABILITÀ (%d/32)", (int)editDraft.scriptRules.size()); ui.Text(rt, rx, top + 6, 13, Pal::Cyan, true);
        if (ui.Button({ rx + 108, top, 136, 28 }, "+ Nuova abilità", Pal::Green, { 6, 30, 18, 255 }, 12.5f)) { if (editDraft.scriptRules.size() < 32) OpenRuleEditor(-1); else SetToast("Massimo 32 abilità per palla"); }
        float bx = rx + rw;
        bx -= 84; if (ui.Button({ bx, top, 84, 28 }, "Sintassi", Pal::PanelHi, Pal::Gold, 12.5f)) { syntaxOpen = true; SND(SFX_CLICK); } bx -= 6;
        bx -= 118; if (ui.Button({ bx, top, 118, 28 }, "Codice / Python", Pal::PanelHi, Pal::Cyan, 12.5f)) {
            codePython = true;
            char hdr[260];
            std::snprintf(hdr, sizeof(hdr), "nome = \"%s\"\nhp = %d\ndanno = %d\nvelocita = %.2f\ntaglia = %.2f\ncolore = (%d,%d,%d)\naccento = (%d,%d,%d)\nmotivo = %d\nscia = %d\nstile = \"%s\"\ncontatto = %d\n",
                editDraft.name.c_str(), editDraft.hp, editDraft.dmg, editDraft.speedMult, editDraft.baseRadius,
                (int)editDraft.color.r, (int)editDraft.color.g, (int)editDraft.color.b,
                (int)editDraft.accentColor.r, (int)editDraft.accentColor.g, (int)editDraft.accentColor.b,
                editDraft.pattern, editDraft.trailStyle, editDraft.visualStyle.c_str(), editDraft.contactMode);
            codeBuf = std::string(hdr) + RulesToPython(editDraft.scriptRules);
            codeErr.clear(); codeOpen = true; SND(SFX_CLICK);
        } bx -= 6;
        bx -= 80; if (ui.Button({ bx, top, 80, 28 }, "Incolla", Pal::PanelHi, Pal::Text, 12.5f)) {
            ParsedBallScript ps = ParseAIScript(ClipGet());
            if (!ps.rules.empty()) { editDraft.scriptRules = ps.rules; SetToast("Regole incollate!"); } else SetToast("Negli appunti non ci sono regole valide");
        }
        Rectangle list = { rx, top + 38, rw, std::max(60.0f, by - 10 - (top + 38)) };
        ui.Panel(list, 12, { 14, 20, 38, 255 }, { 50, 64, 100, 200 }, 1.2f, false);
        float rowH = 30, contentH = std::max(1, (int)editDraft.scriptRules.size()) * rowH + 8, maxScroll = std::max(0.0f, contentH - list.height);
        if (ui.enabled && ui.Inside(list, in.pos)) editScroll -= in.wheel * 40.0f;
        if (ui.enabled && in.down && ui.Inside(list, in.pressPos)) editScroll -= in.dragDy;
        editScroll = std::max(0.0f, std::min(maxScroll, editScroll));
        int del = -1; ui.ScissorBegin({ list.x + 2, list.y + 2, list.width - 4, list.height - 4 });
        if (editDraft.scriptRules.empty()) ui.Wrap("Nessuna regola attiva. Premi '+ Nuova abilità' oppure 'Codice / Python' per scrivere codice libero!", list.x + 14, list.y + 12, list.width - 28, 14, Pal::Dim);
        for (size_t i = 0; i < editDraft.scriptRules.size(); i++) {
            float ry = list.y + 6 + i * rowH - editScroll; if (ry + rowH < list.y || ry > list.y + list.height) continue;
            std::string sm = RuleSummary(editDraft.scriptRules[i]);
            ui.Text(ui.Fit(sm, list.width - 74, 14).c_str(), list.x + 14, ry + 5, 14, Pal::Text);
            if (ui.Click({ list.x + 4, ry, list.width - 64, rowH }) && ui.Inside(list, in.pos)) OpenRuleEditor((int)i);
            if (ui.Button({ list.x + list.width - 46, ry + 1, 34, 26 }, "X", { 120, 32, 48, 255 }, Pal::Text, 12.5f) && ui.Inside(list, in.pos)) del = (int)i;
        }
        ui.ScissorEnd();
        if (del >= 0) editDraft.scriptRules.erase(editDraft.scriptRules.begin() + del);
    }

    if (ui.Button({ lx, by - 44, lw, 36 }, editDraft.pyCode.empty() ? "SCRIVI PYTHON 3 (VERO)" : "MODIFICA PYTHON 3 (ATTIVO!)", editDraft.pyCode.empty() ? Pal::PanelHi : Pal::Blue, editDraft.pyCode.empty() ? Pal::Cyan : WHITE, 14)) { codePython = true; codeBuf = editDraft.pyCode.empty() ? std::string(PyVmStarterTemplate()) : editDraft.pyCode; codeErr.clear(); codeOpen = true; SND(SFX_CLICK); }`n    if (editBuiltin && editTarget && editedIds.count(editTarget->id) && ui.Button({ lx, by, lw, 46 }, "Ripristina originale", { 90, 40, 30, 255 }, Pal::Text, 15)) { ResetEdit(); return; }
    float w3 = (rw - 24) / 3.0f;
    if (ui.Button({ rx, by, w3, 46 }, "PROVA", { 26, 110, 78, 255 }, WHITE, 19)) { StartTraining(editDraft, GameState::EDIT); return; }
    if (ui.Button({ rx + w3 + 12, by, w3, 46 }, "MODIFICA CON AI", Pal::Purple, WHITE, 16.5f)) { OpenAiForEdit(); return; }
    if (ui.Button({ rx + (w3 + 12) * 2, by, w3, 46 }, "SALVA", Pal::Green, { 6, 30, 18, 255 }, 20)) { SaveEdit(); return; }
    if (!in.down) { editHoldId = -1; editHoldFired = 0; editHoldT = 0; }
    if (in.released && !fieldClicked && in.dragDist < 14.0f && ui.enabled) editFocus = 0;
}

void PallaGame::StartTraining(const BallDef& b, GameState returnTo) {
    trainBall = b; trainBall.isDummy = false; trainReturn = returnTo; trainRound = 1; for (auto& st : trainStats) st = TrainStat{}; for (auto& c : trainCurve) c.clear(); trainSettings = false;
    training = true; simSpeed = 1; StartTrainRound(); SND(SFX_CLICK);
}
void PallaGame::BuildTrainOpponent() {
    if (trainCfg.kind == 2) {
        std::vector<const BallDef*> live; for (const auto& b : GetBallCatalog()) if (!b.deleted) live.push_back(&b);
        if (live.empty()) trainCfg.kind = 0;
        else { trainCfg.ballIdx = ((trainCfg.ballIdx % (int)live.size()) + (int)live.size()) % (int)live.size(); trainDummy = *live[trainCfg.ballIdx]; trainDummy.isDummy = false; trainDummy.frozen = false; trainDummy.deleted = false; trainOppMax = trainDummy.hp; return; }
    }
    trainDummy = BallDef{}; trainDummy.id = "__dummy"; trainDummy.isDummy = true; trainDummy.frozen = (trainCfg.kind == 0); trainDummy.hp = std::max(1, trainCfg.hp); trainDummy.shield = std::max(0, trainCfg.shield);
    trainDummy.dmg = 0; trainDummy.speedMult = (trainCfg.kind == 1) ? 0.7f : 0.0f; trainDummy.baseRadius = (trainCfg.kind == 1) ? 1.7f : 1.4f; trainDummy.color = { 148, 163, 184, 255 }; trainDummy.rarity = Rarity::Raro; trainDummy.visualStyle = "none";
    trainDummy.name = std::string(trainCfg.kind == 1 ? "Boss mobile " : "Sacco fermo ") + std::to_string(trainDummy.hp) + " HP"; trainDummy.desc = "Bersaglio prova."; trainOppMax = trainDummy.hp;
}
void PallaGame::StartTrainRound() {
    BuildTrainOpponent();
    float aim = ((float)(rand() % 1000) / 1000.0f - 0.5f) * 1.2f;
    activeMatch.Init({ { &trainBall, nullptr } }, { { &trainDummy, nullptr } }, false, false, aim, 0, 0, 1.0f, 0.0f);
    activeMatch.training = true;
    if (trainDummy.isDummy) for (auto& f : activeMatch.fighters) if (f.def->isDummy) { f.pos = { trainCfg.kind == 1 ? 3.0f : 0.0f, 0.0f }; f.anchor = f.pos; }
    trainCurve[std::max(0, std::min(2, trainRound - 1))].clear(); killCam = 0; killCamPlayed = false; state = GameState::ARENA;
}
void PallaGame::OnTrainRoundEnded() {
    int dh = trainOppMax; bool killed = false;
    for (const auto& f : activeMatch.fighters) if (f.team == 1 && !f.isMinion) { dh = std::max(0, f.hp); killed = f.hp <= 0; break; }
    TrainStat st; st.time = activeMatch.time; st.dmg = std::max(0, trainOppMax - dh); st.oppMax = trainOppMax; st.killed = killed;
    int idx = std::max(0, std::min(2, trainRound - 1)); trainStats[idx] = st; trainCurve[idx].push_back((float)st.dmg); SND(killed ? SFX_WIN : SFX_CLICK);
    if (trainRound >= 3) state = GameState::RESULT;
    else { trainRound++; roundBannerTimer = 0.55f; state = GameState::ROUND_END; }
}
void PallaGame::ExitTraining() { training = false; trainSettings = false; killCam = 0; killCamPlayed = false; simSpeed = 1; state = trainReturn; SND(SFX_CLICK); }
void PallaGame::TrainHud() {
    int dh = trainOppMax; for (const auto& f : activeMatch.fighters) if (f.team == 1 && !f.isMinion) { dh = std::max(0, f.hp); break; }
    int dealt = std::max(0, trainOppMax - dh); float t = std::max(0.1f, activeMatch.time);
    Rectangle l = { 14, 12, 300, 56 }; ui.Panel(l, 16, { 10, 16, 32, 218 }, A(Pal::Green, 0.6f), 1.5f);
    ui.Text("CAMPO DI PROVA", l.x + 16, l.y + 8, 13, Pal::Green, true);
    ui.Text(ui.Fit(trainBall.name, 268, 17, true).c_str(), l.x + 16, l.y + 27, 17, Pal::Text, true);
    char rb[32]; std::snprintf(rb, sizeof(rb), "ROUND %d/3", trainRound);
    ui.Panel({ W * 0.5f - 85, 12, 170, 40 }, 20, { 10, 16, 32, 218 }, Pal::Border, 1.2f); ui.TextC(rb, W * 0.5f, 32, 18, Pal::Text, true);
    char tb[40]; std::snprintf(tb, sizeof(tb), "Tempo %d s", (int)std::ceil(std::max(0.0f, 60.0f - activeMatch.time))); ui.TextC(tb, W * 0.5f, 72, 15, Pal::Muted, true);
    Rectangle r = { W - 314.0f, 12, 300, 66 }; ui.Panel(r, 16, { 10, 16, 32, 218 }, A(Pal::Red, 0.6f), 1.5f);
    ui.Text(ui.Fit(trainDummy.name, 170, 13, true).c_str(), r.x + 16, r.y + 8, 13, Pal::Red, true);
    char hb[32]; std::snprintf(hb, sizeof(hb), "%d / %d", dh, trainOppMax); ui.TextR(hb, r.x + r.width - 16, r.y + 6, 16, Pal::Text, true);
    ui.Bar({ r.x + 16, r.y + 30, r.width - 32, 10 }, (float)dh / (float)std::max(1, trainOppMax), Pal::Red, { 40, 48, 72, 255 });
    char db[64]; std::snprintf(db, sizeof(db), "Danno %d   -   %.0f al secondo", dealt, (float)dealt / t); ui.Text(db, r.x + 16, r.y + 45, 13, Pal::Muted);
}

static std::string ShareText(const BallDef& d) {
    std::string t = "PALLA-VS-PALLA v1\n" + ScriptText(d);
    if (!d.isCustom || !d.abilityId.empty()) t += "ABILITY: " + d.ability() + "\n";
    return t;
}
static bool ParseShareText(const std::string& text, BallDef& out) {
    if (text.size() < 20 || text.size() > 16000) return false;
    ParsedBallScript ps = ParseAIScript(text);
    if (ps.name.empty() || (!HasKeyLine(text, "NAME") && !HasKeyLine(text, "NOME"))) return false;
    BallDef b; b.isCustom = true; b.name = ps.name; b.rarity = ps.rarity; b.hp = ps.hp; b.dmg = ps.dmg; b.speedMult = ps.speed; b.baseRadius = ps.size;
    b.color = ps.color; b.accentColor = ps.accentColor; b.pattern = ps.pattern; b.trailStyle = ps.trailStyle; b.contactMode = ps.contactMode;
    b.visualStyle = ps.style; b.scriptRules = ps.rules; b.desc = ps.chatMsg;
    b.regen = ps.regen; b.shield = ps.shield; b.reflect = ps.reflect; b.lifesteal = ps.lifesteal; b.power = ps.power;
    if (b.desc.empty()) b.desc = "Palla importata";
    ApplyDraftTo(b, b); out = b; return true;
}
void PallaGame::ShareBall(const BallDef& b) { ClipSet(ShareText(b)); SetToast("Palla copiata negli appunti!"); SND(SFX_CLICK); }
void PallaGame::DuplicateBall(const BallDef& src) {
    BallDef b = src; b.id = NewCustomId(); b.isCustom = true; b.deleted = false; b.isDummy = false; b.frozen = false; b.abilityId.clear(); b.power = 1.0f;
    b.name = (src.name.size() > 14 ? src.name.substr(0, 14) : src.name) + " (copia)";
    b.customPrompt = ScriptText(b); GetBallCatalog().push_back(b); WriteCustomBalls();
    spriteQueue.push_back(&GetBallCatalog().back()); SetToast("Copia creata!"); OpenEditor(&GetBallCatalog().back());
}
bool PallaGame::ImportBall() {
    BallDef b; if (!ParseShareText(ClipGet(), b)) { SetToast("Negli appunti non c'è una palla valida"); return false; }
    b.id = NewCustomId(); b.customPrompt = ScriptText(b); GetBallCatalog().push_back(b); WriteCustomBalls();
    spriteQueue.push_back(&GetBallCatalog().back()); SetToast("Importata: " + b.name); SND(SFX_WIN); return true;
}
void PallaGame::DeleteBall(BallDef* b) {
    if (!b || !b->isCustom) return;
    b->deleted = true; WriteCustomBalls(); SetToast("Palla eliminata"); editTarget = nullptr; delConfirm = 0; state = GameState::COLLECTION; SND(SFX_KO);
}

static float RunRate(const BallDef& ball, const std::vector<BallDef>& pool, int matches, unsigned seed, const std::atomic<bool>& cancel, const std::function<void()>& tick) {
    srand(seed); static const GameAudio none{}; int wins = 0, done = 0;
    std::vector<int> cand; for (size_t i = 0; i < pool.size(); i++) if (pool[i].id != ball.id) cand.push_back((int)i);
    if (cand.empty()) return 0.5f;
    for (int k = 0; k < matches && !cancel.load(); k++) {
        const BallDef& foe = pool[(size_t)cand[(size_t)rand() % cand.size()]];
        ArenaMatch m; m.Init({ { &ball, nullptr } }, { { &foe, nullptr } }, false, false, (k & 1) ? -0.3f : 0.3f, 0, 0, 1.0f, 0.0f);
        float t = 0; while (!m.ended && t < 120.0f && !cancel.load()) { m.Update(1.0f / 60.0f, &none, false); t += 1.0f / 60.0f; }
        if (cancel.load()) break;
        done++; if (m.winnerTeam == 0) wins++; tick();
    }
    return done ? (float)wins / (float)done : 0.5f;
}
void PallaGame::StopRate() { rateCancel.store(true); if (rateThread.joinable()) rateThread.join(); rateRunning.store(false); }
void PallaGame::StartTierJob() {
    if (rateRunning.load()) return; if (rateThread.joinable()) rateThread.join();
    std::vector<BallDef> pool, all; for (const auto& b : GetBallCatalog()) { if (b.deleted) continue; if (!b.isCustom) pool.push_back(b); all.push_back(b); }
    const int M = 14; rateKind.store(1); rateTotal.store((int)all.size() * M); rateDone.store(0); rateCancel.store(false); rateOk.store(false); rateFinished.store(false); rateRunning.store(true);
    rateThread = std::thread([this, pool, all, M]() {
        std::vector<RateEntry> out; unsigned seed = 1000;
        for (const auto& b : all) { if (rateCancel.load()) break; float wr = RunRate(b, pool, M, seed++, rateCancel, [this]() { rateDone++; }); out.push_back({ b.id, wr }); }
        bool ok = !rateCancel.load();
        { std::lock_guard<std::mutex> lk(rateMx); if (ok) rateResults = std::move(out); }
        rateOk.store(ok); rateRunning.store(false); rateFinished.store(true);
    });
}
void PallaGame::StartEditRate() {
    if (rateRunning.load()) return; if (rateThread.joinable()) rateThread.join();
    std::vector<BallDef> pool; for (const auto& b : GetBallCatalog()) if (!b.deleted && !b.isCustom) pool.push_back(b);
    BallDef ball = editDraft; ball.isDummy = false; ball.frozen = false; editRatedSnap = ScriptText(editDraft); editRated = false;
    const int M = 24; rateKind.store(2); rateTotal.store(M); rateDone.store(0); rateCancel.store(false); rateOk.store(false); rateFinished.store(false); rateRunning.store(true);
    rateThread = std::thread([this, pool, ball, M]() {
        float wr = RunRate(ball, pool, M, 777u, rateCancel, [this]() { rateDone++; }); bool ok = !rateCancel.load();
        { std::lock_guard<std::mutex> lk(rateMx); if (ok) { rateResults.clear(); rateResults.push_back({ ball.id, wr }); } }
        rateOk.store(ok); rateRunning.store(false); rateFinished.store(true);
    });
}
void PallaGame::ApplySuggestedRarities() {
    int changed = 0; std::lock_guard<std::mutex> lk(rateMx);
    for (auto& b : GetBallCatalog()) {
        if (!b.isCustom || b.deleted) continue;
        for (const auto& e : rateResults) if (e.id == b.id) { Rarity r = SuggestRarity(e.winrate); if (r != b.rarity) { b.rarity = r; changed++; spriteRefresh.push_back(&b); } }
    }
    if (changed > 0) WriteCustomBalls();
    SetToast(changed > 0 ? "Rarità aggiornata su " + std::to_string(changed) + " palle" : "Rarità già in linea");
}
void PallaGame::ScreenTier() {
    DrawRectangleGradientH(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 5, 8, 18, 170 }, { 5, 8, 18, 70 });
    TopBar("", true); Rail();
    float cx = 236, cw = W - cx - 16; bool running = rateRunning.load() && rateKind.load() == 1;
    ui.Text("CLASSIFICA DI POTENZA", cx, 74, 24, Pal::Gold, true);
    ui.Text("Ogni palla affronta 14 avversari casuali.", cx, 104, 13.5f, Pal::Muted);
    if (running) {
        ui.Bar({ cx, 134, cw - 150, 18 }, (float)rateDone.load() / (float)std::max(1, rateTotal.load()), Pal::Cyan, { 36, 44, 70, 255 });
        char pb[64]; std::snprintf(pb, sizeof(pb), "Calcolo... %d/%d match", rateDone.load(), rateTotal.load()); ui.Text(pb, cx, 156, 13.5f, Pal::Muted);
        if (ui.Button({ cx + cw - 140, 126, 140, 38 }, "STOP", { 170, 40, 60, 255 }, WHITE, 15)) rateCancel.store(true);
    } else {
        if (ui.Button({ cx, 126, 250, 40 }, rateHave ? "RICALCOLA CLASSIFICA" : "CALCOLA CLASSIFICA", Pal::Green, { 6, 30, 18, 255 }, 15)) StartTierJob();
        bool anyCustom = false; for (const auto& b : GetBallCatalog()) if (b.isCustom && !b.deleted) anyCustom = true;
        if (ui.Button({ cx + 262, 126, 320, 40 }, "ALLINEA RARITÀ PALLE AI", Pal::PanelHi, Pal::Gold, 14, !rateHave || !anyCustom)) ApplySuggestedRarities();
    }
    Rectangle area = { cx, 176, cw, H - 176 - 10 };
    ui.Panel(area, 14, { 12, 18, 34, 235 }, Pal::Border, 1.2f, false);
    if (!rateHave) { ui.Wrap("Premi CALCOLA CLASSIFICA per misurare la potenza di tutte le palle.", area.x + 24, area.y + 24, area.width - 48, 15, Pal::Dim); return; }
    struct Row { const BallDef* d; float wr; }; std::vector<Row> rows;
    { std::lock_guard<std::mutex> lk(rateMx); for (const auto& e : rateResults) for (const auto& b : GetBallCatalog()) if (!b.deleted && b.id == e.id) rows.push_back({ &b, e.winrate }); }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.wr > b.wr; });
    float rowH = 54, contentH = rows.size() * rowH + 8, maxScroll = std::max(0.0f, contentH - area.height); const InputState& in = ui.in;
    if (ui.enabled && ui.Inside(area, in.pos)) tierScroll -= in.wheel * 60.0f;
    if (ui.enabled && in.down && ui.Inside(area, in.pressPos)) tierScroll -= in.dragDy;
    tierScroll = std::max(0.0f, std::min(maxScroll, tierScroll));
    ui.ScissorBegin({ area.x + 2, area.y + 2, area.width - 4, area.height - 4 });
    for (size_t i = 0; i < rows.size(); i++) {
        float y = area.y + 4 + i * rowH - tierScroll; if (y + rowH < area.y || y > area.y + area.height) continue;
        const Row& r = rows[i]; Rectangle rr = { area.x + 8, y, area.width - 16, rowH - 6 }; char tl = TierLetter(r.wr);
        DrawRectangleRounded(rr, 0.22f, 8, (i & 1) ? Color{ 20, 28, 50, 255 } : Color{ 17, 24, 44, 255 });
        char nb[12]; std::snprintf(nb, sizeof(nb), "%d", (int)i + 1); ui.TextC(nb, rr.x + 24, rr.y + rr.height * 0.5f, 16, Pal::Muted, true);
        const RenderTexture2D* rt = GetSprite(r.d); Rectangle sp = { rr.x + 46, rr.y + 1, rr.height - 2, rr.height - 2 };
        if (rt) DrawSprite(*rt, sp); else ui.Orb(sp.x + sp.width * 0.5f, sp.y + sp.height * 0.5f, 14, r.d->color);
        float nx = rr.x + 46 + rr.height + 8; ui.Text(ui.Fit(r.d->name, 190, 16, true).c_str(), nx, rr.y + 8, 16, Pal::Text, true);
        float bx = nx + 240, bw = std::max(60.0f, rr.x + rr.width - 120 - bx);
        ui.Bar({ bx, rr.y + 19, bw, 14 }, r.wr, TierColor(tl), { 36, 44, 70, 255 });
        char pc[16]; std::snprintf(pc, sizeof(pc), "%d%%", (int)std::floor(r.wr * 100.0f + 0.5f)); ui.TextR(pc, rr.x + rr.width - 58, rr.y + 14, 17, Pal::Text, true);
        char tls[2] = { tl, 0 }; DrawCircleV({ rr.x + rr.width - 28, rr.y + rr.height * 0.5f }, 18, A(TierColor(tl), 0.22f)); ui.TextC(tls, rr.x + rr.width - 28, rr.y + rr.height * 0.5f, 22, TierColor(tl), true);
    }
    ui.ScissorEnd();
}

float PallaGame::StatRow(int id, const char* label, float v, float hmin, float hmax, float smin, float smax, float step, const char* fmt, Color c, Rectangle r, bool isInt, bool* changedOut) {
    char t[24]; std::snprintf(t, sizeof(t), fmt, v); ui.Text(label, r.x + 2, r.y, 12, Pal::Muted, true); ui.TextR(t, r.x + r.width - 2, r.y - 2, 16, Pal::Text, true);
    Rectangle mb = { r.x, r.y + 18, 30, 30 }, pb = { r.x + r.width - 30, r.y + 18, 30, 30 }, sr = { r.x + 36, r.y + 16, r.width - 72, 34 };
    float nv = v; bool changed = false;
    auto stepBtn = [&](Rectangle b, const char* lab, int bid, int dir) {
        bool clicked = ui.Button(b, lab, Pal::PanelHi, Pal::Text, 17); int n = 0;
        if (ui.Held(b)) { if (editHoldId != bid) { editHoldId = bid; editHoldT = 0; editHoldFired = 0; } editHoldT += frameDt;
            if (editHoldT > 0.45f) { int ticks = (int)((editHoldT - 0.45f) / 0.05f) + 1; if (ticks > editHoldFired) { n = ticks - editHoldFired; editHoldFired = ticks; } } }
        if (clicked && editHoldFired == 0) n = 1;
        if (n > 0) { nv = ClampF(nv + dir * step * (float)n * (n > 6 ? 2.0f : 1.0f), hmin, hmax); changed = true; }
    };
    stepBtn(mb, "-", id * 2, -1); stepBtn(pb, "+", id * 2 + 1, +1);
    float sv = ClampF(nv, smin, smax); if (ui.Slider(sr, sv, smin, smax, c, isInt)) { nv = sv; changed = true; }
    if (isInt) nv = std::floor(nv + 0.5f); else nv = std::floor(nv * 100.0f + 0.5f) / 100.0f;
    if (changedOut) *changedOut = changed; return nv;
}

void PallaGame::TrainSettingsModal() {
    ui.enabled = true; DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 3, 5, 12, 190 });
    Rectangle r = { W * 0.5f - 290, std::max(10.0f, H * 0.5f - 215), 580, 430 }; ui.Panel(r, 22, { 16, 23, 42, 255 }, A(Pal::Gold, 0.7f), 1.8f);
    ui.Text("Impostazioni della prova", r.x + 26, r.y + 18, 22, Pal::Text, true);
    static const char* kn[3] = { "Sacco fermo", "Boss mobile", "Palla del gioco" }; float cw = (r.width - 52 - 16) / 3.0f;
    for (int i = 0; i < 3; i++) if (ui.Chip({ r.x + 26 + i * (cw + 8), r.y + 62, cw, 34 }, kn[i], i == 2 ? Pal::Red : Pal::Cyan, trainCfg.kind == i, 14)) trainCfg.kind = i;
    float y = r.y + 114;
    if (trainCfg.kind < 2) {
        bool ch = false; float v = StatRow(901, "VITA DEL BERSAGLIO", (float)trainCfg.hp, 10, 20000, 100, 3000, 50, "%.0f", Pal::Red, { r.x + 26, y, r.width - 52, 62 }, true, &ch); if (ch) trainCfg.hp = (int)v;
        v = StatRow(902, "SCUDO DEL BERSAGLIO", (float)trainCfg.shield, 0, 5000, 0, 1000, 25, "%.0f", { 56, 189, 248, 255 }, { r.x + 26, y + 70, r.width - 52, 62 }, true, &ch); if (ch) trainCfg.shield = (int)v;
    } else {
        std::vector<const BallDef*> live; for (const auto& b : GetBallCatalog()) if (!b.deleted) live.push_back(&b);
        if (!live.empty()) {
            trainCfg.ballIdx = ((trainCfg.ballIdx % (int)live.size()) + (int)live.size()) % (int)live.size(); const BallDef* o = live[trainCfg.ballIdx];
            Rectangle card = { r.x + 26, y, r.width - 52, 96 }; ui.Panel(card, 14, { 22, 30, 54, 255 }, A(RarityColor(o->rarity), 0.6f), 1.5f, false);
            if (ui.Button({ card.x + 8, card.y + 28, 40, 40 }, "<", Pal::PanelHi, Pal::Text, 20)) trainCfg.ballIdx--;
            if (ui.Button({ card.x + card.width - 48, card.y + 28, 40, 40 }, ">", Pal::PanelHi, Pal::Text, 20)) trainCfg.ballIdx++;
            const RenderTexture2D* rt = GetSprite(o); Rectangle sp = { card.x + 62, card.y + 4, 88, 88 }; if (rt) DrawSprite(*rt, sp); else ui.Orb(sp.x + 44, sp.y + 44, 22, o->color);
            ui.Text(ui.Fit(o->name, card.width - 230, 20, true).c_str(), card.x + 162, card.y + 18, 20, Pal::Text, true);
        }
    }
    if (ui.Button({ r.x + 26, r.y + r.height - 70, 330, 52 }, "APPLICA E RIAVVIA", Pal::Green, { 6, 30, 18, 255 }, 17)) { trainSettings = false; StartTrainRound(); SND(SFX_CLICK); return; }
    if (ui.Button({ r.x + r.width - 186, r.y + r.height - 70, 160, 52 }, "Chiudi", Pal::PanelHi, Pal::Text, 17)) { trainSettings = false; SND(SFX_CLICK); }
}