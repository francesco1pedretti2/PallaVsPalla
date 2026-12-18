#include "game.hpp"
#include "render.hpp"
#include "ui_helpers.hpp"
#include "py_vm.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <sstream>
#include <thread>

static std::mutex g_diagMx; static std::string g_diagText; static std::atomic<bool> g_diagBusy{false};
void StartDiag() {
    if (g_diagBusy.exchange(true)) return;
    { std::lock_guard<std::mutex> lk(g_diagMx); g_diagText.clear(); }
    std::thread([]() {
        std::string r; try { r = NativeNetDiagnose(); } catch (...) { r = "Errore interno nel test."; }
        { std::lock_guard<std::mutex> lk(g_diagMx); g_diagText = r; }
        g_diagBusy.store(false);
    }).detach();
}

void PallaGame::DiagModal() {
    ui.enabled = true; DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 3, 5, 12, 190 });
    Rectangle r = { W * 0.5f - 290, std::max(10.0f, H * 0.5f - 190), 580, 380 }; ui.Panel(r, 22, { 16, 23, 42, 255 }, A(Pal::Cyan, 0.7f), 1.8f);
    ui.Text("Test della rete", r.x + 26, r.y + 18, 22, Pal::Text, true);
    std::string t; { std::lock_guard<std::mutex> lk(g_diagMx); t = g_diagText; }
    bool busy = g_diagBusy.load();
    if (busy) { ui.Text("Controllo in corso...", r.x + 26, r.y + 64, 17, Pal::Cyan); }
    else ui.Wrap(t.empty() ? "Nessun risultato." : t, r.x + 26, r.y + 64, r.width - 52, 16, Pal::Text, true, false, 8);
    if (ui.Button({ r.x + 26, r.y + r.height - 70, 200, 50 }, "Riprova", Pal::Cyan, { 6, 24, 34, 255 }, 17, busy)) StartDiag();
    if (ui.Button({ r.x + r.width - 186, r.y + r.height - 70, 160, 50 }, "Chiudi", Pal::PanelHi, Pal::Text, 17)) diagOpen = false;
}

void PallaGame::KeyModal() {
    ui.enabled = true; bool busy = aiBusy.load();
    DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 3, 5, 12, 200 });
    Rectangle r = { W * 0.5f - 285, std::max(14.0f, H * 0.5f - 225), 570, 450 }; ui.Panel(r, 22, { 16, 23, 42, 255 }, A(Pal::Cyan, 0.7f), 1.8f);
    ui.Text("Chiave API di Google AI Studio", r.x + 26, r.y + 20, 22, Pal::Text, true);
    ui.Wrap("1) Tocca \"Ottieni key\" e crea una chiave gratuita.   2) Incollala qui sotto.   3) Oppure usa l'AI Locale offline senza nessuna chiave!", r.x + 26, r.y + 56, r.width - 52, 14, Pal::Muted);
    Rectangle f = { r.x + 26, r.y + 122, r.width - 52, 54 };
    ui.Panel(f, 14, { 10, 15, 30, 255 }, ui.Held(f) ? Pal::Cyan : Pal::Border, 1.5f, false);
    std::string k = modalKey, shown; if (!k.empty()) { shown = k.size() > 10 ? std::string(std::min<size_t>(22, k.size() - 6), '*') + k.substr(k.size() - 6) : k; }
    if (shown.empty()) ui.Text("Incolla qui la chiave (AQ.Ab... o AIza...)", f.x + 14, f.y + 17, 16, Pal::Dim); else ui.Text(ui.Fit(shown, f.width - 28, 17).c_str(), f.x + 14, f.y + 16, 17, Pal::Text);
    if (ui.Click(f)) {
#ifdef __ANDROID__
        nativeTarget = 2; OpenNativeInputDialog("Incolla la Gemini API Key", modalKey);
#endif
    }
    float by = f.y + 72;
    if (ui.Button({ r.x + 26, by, 150, 42 }, "Incolla", Pal::PanelHi, Pal::Text, 15)) { std::string cl = ClipGet(); if (!cl.empty()) { modalKey = SanitizeApiKey(cl); modalError.clear(); } else SetToast("Appunti vuoti"); }
    if (ui.Button({ r.x + 186, by, 150, 42 }, "Ottieni key", Pal::Blue, WHITE, 15)) OpenURL("https://aistudio.google.com/apikey");
    if (ui.Button({ r.x + 346, by, r.width - 372, 42 }, "Cancella", Pal::PanelHi, Pal::Text, 15)) { modalKey.clear(); modalError.clear(); }
    if (!modalError.empty()) ui.Wrap(modalError, r.x + 26, by + 54, r.width - 52, 13.5f, { 255, 150, 165, 255 }, true, false, 4);
    else if (busy) { char tb[40]; std::snprintf(tb, sizeof(tb), "Verifico la chiave... %ds", (int)aiBusyTime); ui.Text(tb, r.x + 26, by + 56, 15, Pal::Cyan); }
    float fy = r.y + r.height - 24 - 52;
    if (modalOffer && !modalError.empty()) {
        if (ui.Button({ r.x + 26, fy - 94, r.width - 52, 40 }, "Salva comunque (senza verifica)", Pal::PanelHi, Pal::Orange, 14.5f)) { geminiApiKey = SanitizeApiKey(modalKey); WriteKey(); keyModal = false; modalOffer = false; SetToast("Chiave salvata"); }
    }
    if (ui.Button({ r.x + 26, fy - 48, r.width - 52, 40 }, "Oppure usa AI Locale (0ms) senza API Key", Pal::PanelHi, Pal::Green, 14.5f)) { aiMode = 2; AiSetMode(2); WriteKey(); keyModal = false; SetToast("AI Locale 0ms attiva!"); }
    if (ui.Button({ r.x + 26, fy, 160, 52 }, "Chiudi", Pal::PanelHi, Pal::Text, 17)) keyModal = false;
    if (ui.Button({ r.x + 196, fy, r.width - 222, 52 }, busy ? "VERIFICA IN CORSO..." : "VERIFICA E SALVA", Pal::Green, { 6, 30, 18, 255 }, 18, busy || modalKey.empty())) { modalError.clear(); StartAiJob(AiJob::VERIFY); }
}

namespace {
enum { P_AMT = 1, P_CNT = 2, P_DUR = 4, P_RAD = 8, P_SPD = 16, P_BNC = 32, P_HOME = 64, P_PIERCE = 128, P_TRACK = 256, P_WH = 512, P_VAR = 1024, P_IGN = 2048, P_ANG = 4096 };
enum { CH_POS = 1, CH_TGT_ES = 2, CH_TGT_NA = 4, CH_STAT = 8, CH_HAZ = 16, CH_GRAV = 32, CH_TELE = 64, CH_TXT = 128 };
struct ActUi { const char* name; const char* label; int cat; int params; int chips; };
const ActUi kActs[] = {
    { "PROJ", "Proiettili", 0, P_AMT | P_CNT | P_SPD | P_RAD | P_BNC | P_HOME | P_PIERCE | P_ANG, 0 },
    { "HOMING_MISSILE", "Missili Esplosivi", 0, P_AMT | P_CNT | P_SPD | P_RAD | P_BNC | P_ANG, 0 },
    { "LASER", "Laser rimbalzanti", 0, P_AMT | P_CNT | P_BNC | P_ANG, 0 },
    { "CHAIN_LIGHTNING", "Fulmine a Catena", 0, P_AMT | P_CNT | P_DUR | P_IGN, 0 },
    { "ULTRA_BEAM", "Raggio continuo", 0, P_AMT | P_DUR | P_BNC | P_TRACK | P_ANG, 0 },
    { "METEOR", "Pioggia di Meteore", 0, P_AMT | P_CNT | P_RAD | P_IGN, CH_POS },
    { "DAMAGE", "Danno diretto", 0, P_AMT | P_IGN, CH_TGT_NA },
    { "EXPLODE", "Esplosione", 0, P_AMT | P_RAD | P_IGN, 0 },
    { "SHOCKWAVE", "Onda d'urto", 0, P_AMT | P_RAD | P_IGN, 0 },
    { "HEAL", "Cura", 1, P_AMT, 0 }, { "CLEANSE_HEAL", "Purifica + Cura", 1, P_AMT, 0 },
    { "STEAL_HP", "Ruba vita", 1, P_AMT | P_IGN, 0 }, { "VAMPIRIC_AURA", "Aura Vampirica", 1, P_AMT | P_RAD | P_IGN, 0 },
    { "SHIELD_BURST", "Scudo + Onda", 1, P_AMT | P_RAD, 0 }, { "ADD_STAT", "Potenziamento", 1, P_AMT, CH_STAT },
    { "ORBIT_SAW", "+Lame Orbitanti", 1, P_CNT, 0 }, { "GIANT_MODE", "Modalità Gigante", 1, P_AMT | P_DUR | P_RAD, 0 },
    { "TELEPORT", "Teletrasporto", 2, 0, CH_TELE }, { "SWAP_POS", "Scambia Posizione", 2, 0, 0 },
    { "DASH", "Scatto", 2, P_SPD | P_ANG, 0 }, { "INVERT_VEL", "Inverti rotta", 2, 0, CH_TGT_ES },
    { "SET_POS", "Sposta in un punto", 2, 0, CH_POS }, { "SET_VEL", "Cambia direzione", 2, 0, CH_GRAV },
    { "STUN", "Stordimento", 3, P_DUR, CH_TGT_ES }, { "SLOW", "Rallentamento", 3, P_DUR, CH_TGT_ES },
    { "CONFUSE", "Confusione", 3, P_DUR, 0 }, { "POISON", "Veleno", 3, P_AMT | P_DUR, 0 },
    { "PULL", "Attira il nemico", 3, P_SPD, 0 }, { "PUSH", "Respingi il nemico", 3, P_SPD, 0 },
    { "MAGNET_FIELD", "Campo Magnetico", 3, P_RAD | P_SPD, 0 },
    { "TIME_SCALE", "Tempo lento o fermo", 3, P_AMT | P_DUR, CH_TGT_NA },
    { "GRAVITY_FLIP", "Gravità", 3, P_DUR, CH_GRAV | CH_TGT_NA }, { "FREEZE_PROJ", "Cancella proiettili", 3, 0, 0 },
    { "BLACK_HOLE", "Buco nero", 4, P_AMT | P_DUR | P_RAD | P_SPD, CH_POS },
    { "WALL_BARRIER", "Muro temporaneo", 4, P_DUR | P_WH | P_BNC, CH_POS },
    { "HAZARD", "Trappola o zona", 4, P_AMT | P_DUR | P_RAD, CH_HAZ | CH_POS },
    { "SPAWN_MINION", "Cloni", 4, P_AMT | P_CNT, 0 }, { "MIRROR_CLONE", "Clone Specchio", 4, P_AMT | P_CNT, 0 },
    { "SPAWN_TURRET", "Torretta", 4, P_AMT | P_DUR, 0 },
    { "STEAL_ABILITY", "Ruba l'abilità", 5, 0, 0 }, { "SET_VAR", "Imposta variabile", 5, P_AMT | P_VAR, 0 }, { "DRAW_FX", "Mostra un testo", 5, 0, CH_TXT },
};
const int kNumActs = (int)(sizeof(kActs) / sizeof(kActs[0]));
const char* kCatName[6] = { "Attacco", "Cura e potenziamenti", "Movimento", "Controllo", "Zone ed evocazioni", "Speciali" };
const char* kTrigName[10] = { "All'inizio", "Ogni tot s", "Sempre", "Sul muro", "Al colpo", "Se colpita", "Se uccide", "Quando...", "Sparo hit", "Scudo rotto" };
const char* kTrigTip[10] = { "Una volta all'inizio del round", "A intervalli regolari", "Ogni istante (solo effetti leggeri)", "Ogni volta che rimbalzi sul muro", "Quando tocchi il nemico", "Quando subisci danno", "Quando elimini un nemico", "Appena la condizione diventa vera", "Quando un tuo proiettile colpisce!", "Quando lo scudo si rompe!" };
struct CondP { const char* label; const char* expr; };
const CondP kConds[10] = { { "Vita < 75%", "hppct<75" }, { "Vita < 50%", "hppct<50" }, { "Vita < 25%", "hppct<25" }, { "Vita > 75%", "hppct>75" }, { "Nemico vicino", "dist<4" },
                           { "Nemico lontano", "dist>7" }, { "Nemico < 30% HP", "ehppct<30" }, { "Dopo 10s", "time>10" }, { "3 rimbalzi", "bounces>=3" }, { "5 colpi", "hits>=5" } };
struct PosP { const char* label; const char* x; const char* y; };
const PosP kPos[4] = { { "Sul nemico", "ex", "ey" }, { "Su di me", "x", "y" }, { "Al centro", "0", "0" }, { "A caso", "rand(-5,5)", "rand(-5,5)" } };
const PosP kGrav[4] = { { "Giù", "0", "9" }, { "Su", "0", "-9" }, { "Sinistra", "-9", "0" }, { "Destra", "9", "0" } };
const char* kStatId[9] = { "hp", "maxhp", "dmg", "speed", "r", "blades", "shield", "regen", "reflect" };
const char* kStatNm[9] = { "Vita", "Vita max", "Danno", "Velocità", "Taglia", "Lame", "Scudo", "Regen", "Riflesso" };
const char* kHazId[12] = { "web", "darkweb", "frost", "acid", "shackle", "dice", "spike", "pspike", "bomb", "icebomb", "rail", "cannon" };
const char* kHazNm[12] = { "Ragnatela", "Rag. scura", "Ghiaccio", "Acido", "Catene", "Dadi", "Spuntoni", "Veleno", "Bomba", "GeloBomba", "Binario", "Cannone" };
std::string FmtNum(float v, bool isInt) { char b[24]; if (isInt) std::snprintf(b, sizeof(b), "%d", (int)std::floor(v + 0.5f)); else { std::snprintf(b, sizeof(b), "%.2f", v); std::string t = b; while (t.size() > 1 && t.back() == '0') t.pop_back(); if (!t.empty() && t.back() == '.') t.pop_back(); return t; } return b; }
bool IsNum(const std::string& s, float& out) { if (s.empty()) return false; char* e = nullptr; float v = std::strtof(s.c_str(), &e); if (e == s.c_str() || *e != '\0') return false; out = v; return true; }
const ActUi* FindAct(const std::string& name) { for (int i = 0; i < kNumActs; i++) if (name == kActs[i].name) return &kActs[i]; return nullptr; }
void ActDefaults(ScriptRule& r, const ActUi& a) {
    ScriptRule d; d.trig = r.trig; d.cond = r.cond; d.interval = r.interval; d.once = r.once; d.act = ParseActName(a.name); r = d;
    std::string n = a.name;
    if (n == "PROJ") { r.amt = "8"; r.cnt = "1"; r.spd = "13"; r.rad = "0.28"; }
    else if (n == "HOMING_MISSILE") { r.amt = "9"; r.cnt = "2"; r.spd = "13"; r.rad = "2.4"; }
    else if (n == "LASER") { r.amt = "8"; r.cnt = "2"; r.bnc = 2; }
    else if (n == "CHAIN_LIGHTNING") { r.amt = "9"; r.cnt = "3"; r.dur = "0.6"; }
    else if (n == "METEOR") { r.amt = "11"; r.cnt = "3"; r.rad = "2.5"; r.x = "ex"; r.y = "ey"; }
    else if (n == "ULTRA_BEAM") { r.amt = "3"; r.dur = "2"; r.bnc = 2; }
    else if (n == "DAMAGE") r.amt = "10";
    else if (n == "EXPLODE" || n == "SHOCKWAVE") { r.amt = "15"; r.rad = "3"; }
    else if (n == "HEAL" || n == "CLEANSE_HEAL") r.amt = "12";
    else if (n == "STEAL_HP") r.amt = "8";
    else if (n == "VAMPIRIC_AURA") { r.amt = "6"; r.rad = "3.5"; }
    else if (n == "SHIELD_BURST") { r.amt = "25"; r.rad = "3.5"; }
    else if (n == "ORBIT_SAW") r.cnt = "2";
    else if (n == "GIANT_MODE") { r.amt = "6"; r.dur = "5"; r.rad = "1.5"; }
    else if (n == "ADD_STAT") { r.strArg = "shield"; r.amt = "20"; }
    else if (n == "TELEPORT") r.target = "behind";
    else if (n == "DASH") r.spd = "22";
    else if (n == "INVERT_VEL") r.target = "enemy";
    else if (n == "SET_POS") { r.x = "0"; r.y = "0"; }
    else if (n == "SET_VEL") { r.x = "9"; r.y = "0"; }
    else if (n == "STUN" || n == "SLOW" || n == "CONFUSE") r.dur = "1.5";
    else if (n == "POISON") { r.amt = "4"; r.dur = "4"; }
    else if (n == "PULL" || n == "PUSH") r.spd = "20";
    else if (n == "MAGNET_FIELD") { r.rad = "5"; r.spd = "18"; }
    else if (n == "TIME_SCALE") { r.amt = "0"; r.dur = "2"; }
    else if (n == "GRAVITY_FLIP") { r.dur = "2"; r.x = "0"; r.y = "9"; }
    else if (n == "BLACK_HOLE") { r.x = "ex"; r.y = "ey"; r.amt = "4"; r.dur = "3"; r.rad = "3"; r.spd = "12"; }
    else if (n == "WALL_BARRIER") { r.x = "0"; r.y = "0"; r.dur = "3"; r.w = "4"; r.h = "1"; }
    else if (n == "HAZARD") { r.strArg = "bomb"; r.x = "ex"; r.y = "ey"; r.amt = "12"; r.rad = "1"; r.dur = "3"; }
    else if (n == "SPAWN_MINION" || n == "MIRROR_CLONE") { r.cnt = "2"; r.amt = "30"; }
    else if (n == "SPAWN_TURRET") { r.amt = "6"; r.dur = "5"; }
    else if (n == "SET_VAR") r.amt = "1";
    else if (n == "DRAW_FX") r.strArg = "!";
}
}

void PallaGame::OpenRuleEditor(int idx) {
    ruleIdx = idx; rulePage = 0; ruleTextTarget = 0;
    if (idx >= 0 && idx < (int)editDraft.scriptRules.size()) ruleDraft = editDraft.scriptRules[idx];
    else { ruleDraft = ScriptRule{}; ruleDraft.trig = VmTrig::EVERY; ruleDraft.interval = "2"; ActDefaults(ruleDraft, kActs[0]); }
    const ActUi* a = FindAct(VmActName(ruleDraft.act)); ruleCat = a ? a->cat : 0; ruleEdit = true; SND(SFX_CLICK);
}

void PallaGame::RuleEditorModal() {
    ui.enabled = true;
    DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 3, 5, 12, 200 });
    Rectangle r = { W * 0.5f - 360, std::max(8.0f, H * 0.5f - 275), 720, std::min(550.0f, H - 16.0f) }; ui.Panel(r, 22, { 16, 23, 42, 255 }, A(Pal::Green, 0.7f), 1.8f);
    ui.Text(ruleIdx < 0 ? "Nuova abilità" : "Modifica abilità", r.x + 24, r.y + 14, 22, Pal::Text, true);
    ui.Text(ui.Fit(RuleSummary(ruleDraft), r.width - 48, 14).c_str(), r.x + 24, r.y + 44, 14, Pal::Cyan, true);
    static const char* pages[3] = { "1  QUANDO", "2  COSA FA", "3  PARAMETRI" }; float tw = (r.width - 48 - 16) / 3.0f;
    for (int i = 0; i < 3; i++) if (ui.Chip({ r.x + 24 + i * (tw + 8), r.y + 68, tw, 32 }, pages[i], Pal::Green, rulePage == i, 13.5f)) rulePage = i;
    float x = r.x + 24, w = r.width - 48, y = r.y + 114, footY = r.y + r.height - 66;
    auto chips = [&](float cy, int n, int cols, int sel, const std::function<const char*(int)>& label, Color c) -> int {
        int hit = -1; float cw = (w - (cols - 1) * 8.0f) / cols;
        for (int i = 0; i < n; i++) { Rectangle cr = { x + (i % cols) * (cw + 8), cy + (i / cols) * 34.0f, cw, 28 }; if (ui.Chip(cr, label(i), c, sel == i, 12)) hit = i; }
        return hit;
    };
    auto rows = [](int n, int cols) { return (n + cols - 1) / cols; };
    auto numRow = [&](int id, int txtId, const char* label, std::string& field, float def, float mn, float mx, float step, bool isInt, Rectangle rr) {
        float cur; Rectangle fr = { rr.x + rr.width - 34, rr.y + 16, 34, 30 }; Rectangle sr = { rr.x, rr.y, rr.width - 40, rr.height };
        if (ui.Button(fr, "F", ruleTextTarget == txtId ? Pal::Gold : Pal::PanelHi, ruleTextTarget == txtId ? Color{15,20,30,255} : Pal::Gold, 13)) {
            ruleTextTarget = txtId; nativeTarget = 6; OpenNativeInputDialog(label, field);
        }
        if (!IsNum(field, cur)) {
            ui.Text(label, sr.x + 2, sr.y, 12, Pal::Muted, true); ui.Text(ui.Fit("formula: " + field, sr.width - 96, 13).c_str(), sr.x + 2, sr.y + 24, 13, Pal::Gold);
            if (ui.Button({ sr.x + sr.width - 92, sr.y + 16, 92, 30 }, "Numero", Pal::PanelHi, Pal::Text, 12)) field = FmtNum(def, isInt); return;
        }
        bool ch = false; float v = StatRow(id, label, std::max(mn, std::min(mx, cur)), mn, mx, mn, mx, step, isInt ? "%.0f" : "%.2f", Pal::Cyan, sr, isInt, &ch); if (ch) field = FmtNum(v, isInt);
    };

    if (rulePage == 0) {
        ui.Text("QUANDO SCATTA", x, y, 12, Pal::Green, true); y += 18;
        int t = chips(y, 10, 5, (int)ruleDraft.trig, [&](int i) { return kTrigName[i]; }, Pal::Cyan); if (t >= 0) ruleDraft.trig = (VmTrig)t; y += rows(10, 5) * 34.0f + 4;
        ui.Text(kTrigTip[(int)ruleDraft.trig], x, y, 13, Pal::Muted); y += 26;
        if (ruleDraft.trig == VmTrig::EVERY) numRow(801, 3, "OGNI QUANTI SECONDI", ruleDraft.interval, 2.0f, 0.05f, 60.0f, 0.1f, false, { x, y, w, 62 });
        if (ruleDraft.trig == VmTrig::WHEN) {
            ui.Text("CONDIZIONE", x, y, 12, Pal::Green, true); y += 18; int sel = -1; for (int i = 0; i < 10; i++) if (ruleDraft.cond == kConds[i].expr) sel = i;
            int c = chips(y, 10, 5, sel, [&](int i) { return kConds[i].label; }, Pal::Orange); if (c >= 0) ruleDraft.cond = kConds[c].expr; y += rows(10, 5) * 34.0f + 4;
            ui.Text(("Formula:  " + ruleDraft.cond).c_str(), x, y + 4, 13, Pal::Gold);
            if (ui.Button({ x + w - 160, y - 2, 160, 28 }, "Scrivi formula", Pal::PanelHi, Pal::Gold, 12.5f)) { ruleTextTarget = 1; nativeTarget = 6; OpenNativeInputDialog("Condizione (es. hppct<40 && dist<5)", ruleDraft.cond); }
            y += 28;
        }
        float fy = std::max(y + 8, r.y + 332.0f);
        if (ui.Chip({ x, fy, 210, 32 }, ruleDraft.once ? "Una sola volta: SÌ" : "Una sola volta: NO", Pal::Gold, ruleDraft.once, 13)) ruleDraft.once = !ruleDraft.once;
        { float rv = (float)ruleDraft.repeat; bool rch = false; rv = StatRow(809, "RIPETI VOLTE", rv, 1, 30, 1, 30, 1, "%.0f", Pal::Purple, { x + 230, fy - 14, w - 230, 58 }, true, &rch); if (rch) ruleDraft.repeat = (int)rv; }
    } else if (rulePage == 1) {
        ui.Text("CATEGORIA", x, y, 12, Pal::Green, true); y += 18;
        int c = chips(y, 6, 3, ruleCat, [&](int i) { return kCatName[i]; }, Pal::Purple); if (c >= 0) ruleCat = c; y += rows(6, 3) * 34.0f + 8;
        ui.Text("AZIONE SPECIALE", x, y, 12, Pal::Green, true); y += 18;
        std::vector<int> idx; for (int i = 0; i < kNumActs; i++) if (kActs[i].cat == ruleCat) idx.push_back(i);
        int sel = -1; for (size_t k = 0; k < idx.size(); k++) if (ruleDraft.act == ParseActName(kActs[idx[k]].name)) sel = (int)k;
        int a = chips(y, (int)idx.size(), 3, sel, [&](int k) { return kActs[idx[k]].label; }, Pal::Cyan); if (a >= 0) ActDefaults(ruleDraft, kActs[idx[a]]);
    } else {
        const ActUi* a = FindAct(VmActName(ruleDraft.act)); if (!a) a = &kActs[0];
        ui.Text(a->label, x, y, 17, Pal::Text, true); y += 26;
        if (a->chips & CH_TGT_ES) { int sel = (ruleDraft.target == "self") ? 1 : 0; static const char* nm[2] = { "Il nemico", "Me stesso" };
            int c = chips(y, 2, 2, sel, [&](int i) { return nm[i]; }, Pal::Cyan); if (c >= 0) ruleDraft.target = (c == 1) ? "self" : (std::string(a->name) == "INVERT_VEL" ? "enemy" : "nearest"); y += 34; }
        if (a->chips & CH_TGT_NA) { int sel = (ruleDraft.target == "all") ? 1 : 0; static const char* nm[2] = { "Il nemico", "Tutti (anche me)" };
            int c = chips(y, 2, 2, sel, [&](int i) { return nm[i]; }, Pal::Cyan); if (c >= 0) ruleDraft.target = (c == 1) ? "all" : "nearest"; y += 34; }
        if (a->chips & CH_STAT) { int sel = -1; for (int i = 0; i < 9; i++) if (ruleDraft.strArg == kStatId[i]) sel = i;
            int c = chips(y, 9, 5, sel, [&](int i) { return kStatNm[i]; }, Pal::Green); if (c >= 0) ruleDraft.strArg = kStatId[c]; y += rows(9, 5) * 34.0f + 2; }
        if (a->chips & CH_HAZ) { int sel = -1; for (int i = 0; i < 12; i++) if (ruleDraft.strArg == kHazId[i]) sel = i;
            int c = chips(y, 12, 4, sel, [&](int i) { return kHazNm[i]; }, Pal::Orange); if (c >= 0) ruleDraft.strArg = kHazId[c]; y += rows(12, 4) * 34.0f + 2; }
        if (a->chips & CH_POS) { int sel = -1; for (int i = 0; i < 4; i++) if (ruleDraft.x == kPos[i].x && ruleDraft.y == kPos[i].y) sel = i;
            int c = chips(y, 4, 4, sel, [&](int i) { return kPos[i].label; }, Pal::Pink); if (c >= 0) { ruleDraft.x = kPos[c].x; ruleDraft.y = kPos[c].y; } y += 34; }
        if (a->chips & CH_TELE) { int sel = (ruleDraft.target == "behind") ? 0 : (ruleDraft.x == "0" ? 1 : (ruleDraft.x == "rand(-5,5)" ? 2 : -1)); static const char* nm[3] = { "Dietro al nemico", "Al centro", "A caso" };
            int c = chips(y, 3, 3, sel, [&](int i) { return nm[i]; }, Pal::Pink); if (c == 0) ruleDraft.target = "behind"; else if (c == 1) { ruleDraft.target = "nearest"; ruleDraft.x = "0"; ruleDraft.y = "0"; } else if (c == 2) { ruleDraft.target = "nearest"; ruleDraft.x = "rand(-5,5)"; ruleDraft.y = "rand(-5,5)"; } y += 34; }
        if (a->chips & CH_GRAV) { int sel = -1; for (int i = 0; i < 4; i++) if (ruleDraft.x == kGrav[i].x && ruleDraft.y == kGrav[i].y) sel = i;
            int c = chips(y, 4, 4, sel, [&](int i) { return kGrav[i].label; }, Pal::Pink); if (c >= 0) { ruleDraft.x = kGrav[c].x; ruleDraft.y = kGrav[c].y; } y += 34; }

        int pm = a->params; float colW = (w - 20) / 2.0f; int k = 0; const std::string an = a->name;
        auto place = [&]() { Rectangle rr = { x + (k % 2) * (colW + 20), y + (k / 2) * 58.0f, colW, 58 }; k++; return rr; };
        if (pm & P_AMT) { const char* lb = an == "TIME_SCALE" ? "VELOCITÀ TEMPO (0=fermo)" : (an == "ADD_STAT" ? "VARIAZIONE" : (an == "HEAL" ? "CURA (HP)" : "DANNO / VALORE"));
            if (an == "TIME_SCALE") numRow(811, 2, lb, ruleDraft.amt, 0.0f, 0.0f, 2.0f, 0.1f, false, place()); else if (an == "ADD_STAT") numRow(811, 2, lb, ruleDraft.amt, 20.0f, -500.0f, 1000.0f, 1.0f, true, place()); else numRow(811, 2, lb, ruleDraft.amt, 10.0f, 0.0f, 500.0f, 1.0f, true, place()); }
        if (pm & P_CNT) numRow(812, 6, "QUANTITÀ", ruleDraft.cnt, 1.0f, 1.0f, 36.0f, 1.0f, true, place());
        if (pm & P_DUR) numRow(813, 7, "DURATA (SECONDI)", ruleDraft.dur, 3.0f, 0.1f, 30.0f, 0.2f, false, place());
        if (pm & P_RAD) numRow(814, 8, an == "PROJ" ? "GROSSEZZA" : "RAGGIO", ruleDraft.rad, 2.5f, 0.15f, 15.0f, 0.1f, false, place());
        if (pm & P_SPD) numRow(815, 9, an == "BLACK_HOLE" ? "FORZA" : "VELOCITÀ", ruleDraft.spd, 12.0f, -60.0f, 60.0f, 1.0f, true, place());
        if (pm & P_BNC) { float v = (float)ruleDraft.bnc; bool ch = false; v = StatRow(816, an == "WALL_BARRIER" ? "RIFLETTE (0/1)" : "RIMBALZI", v, 0, an == "WALL_BARRIER" ? 1 : 12, 0, an == "WALL_BARRIER" ? 1 : 12, 1, "%.0f", Pal::Cyan, place(), true, &ch); if (ch) ruleDraft.bnc = (int)v; }
        if (pm & P_WH) { numRow(817, 12, "LARGHEZZA", ruleDraft.w, 3.5f, 0.5f, 14.0f, 0.5f, false, place()); numRow(818, 13, "ALTEZZA", ruleDraft.h, 0.8f, 0.4f, 14.0f, 0.2f, false, place()); }
        if (pm & P_VAR) { float v = (float)ruleDraft.varIdx; bool ch = false; v = StatRow(819, "VARIABILE (v0..v5)", v, 0, 5, 0, 5, 1, "v%.0f", Pal::Gold, place(), true, &ch); if (ch) ruleDraft.varIdx = (int)v; }
        y += ((k + 1) / 2) * 58.0f + 2;
        if (pm & P_ANG) {
            static const char* angN[5] = { "Mira nemico", "A caso", "Destra 0", "Basso 90", "Opposto" };
            static const char* angE[5] = { "angle", "rand(0,2*pi)", "0", "pi*0.5", "angle+pi" };
            int asel = -1; for (int i = 0; i < 5; i++) if (ruleDraft.ang == angE[i]) asel = i;
            int ac = chips(y, 5, 5, asel, [&](int i) { return angN[i]; }, Pal::Purple); if (ac >= 0) ruleDraft.ang = angE[ac]; y += 34;
        }
        if (a->chips & CH_TXT) {
            ui.Text(("Testo: \"" + ruleDraft.strArg + "\"").c_str(), x, y + 4, 14, Pal::Text);
            if (ui.Button({ x + w - 180, y, 180, 30 }, "Cambia testo", Pal::PanelHi, Pal::Cyan, 13)) { ruleTextTarget = 4; nativeTarget = 6; OpenNativeInputDialog("Testo sopra la palla", ruleDraft.strArg); }
            y += 34;
        }
        float fx = x; int nf = ((pm & P_HOME) ? 1 : 0) + ((pm & P_PIERCE) ? 1 : 0) + ((pm & P_TRACK) ? 1 : 0) + ((pm & P_IGN) ? 1 : 0); float fw = nf ? (w - (nf - 1) * 8.0f) / nf : 0;
        if (pm & P_HOME) { if (ui.Chip({ fx, y, fw, 30 }, ruleDraft.homing ? "Insegue: SÌ" : "Insegue: NO", Pal::Green, ruleDraft.homing, 12.5f)) ruleDraft.homing = !ruleDraft.homing; fx += fw + 8; }
        if (pm & P_PIERCE) { if (ui.Chip({ fx, y, fw, 30 }, ruleDraft.pierce ? "Trapassa: SÌ" : "Trapassa: NO", Pal::Green, ruleDraft.pierce, 12.5f)) ruleDraft.pierce = !ruleDraft.pierce; fx += fw + 8; }
        if (pm & P_TRACK) { if (ui.Chip({ fx, y, fw, 30 }, ruleDraft.track ? "Segue: SÌ" : "Ruota su sé", Pal::Green, ruleDraft.track, 12.5f)) ruleDraft.track = !ruleDraft.track; fx += fw + 8; }
        if (pm & P_IGN) { if (ui.Chip({ fx, y, fw, 30 }, ruleDraft.ignoreShield ? "Ignora scudo: SÌ" : "Ignora scudo: NO", Pal::Orange, ruleDraft.ignoreShield, 12.5f)) ruleDraft.ignoreShield = !ruleDraft.ignoreShield; }
    }
    if (ui.Button({ r.x + 24, footY, 170, 48 }, "Annulla", Pal::PanelHi, Pal::Text, 16)) { ruleEdit = false; return; }
    if (rulePage < 2 && ui.Button({ r.x + r.width / 2 - 85, footY, 170, 48 }, "Avanti", Pal::PanelHi, Pal::Cyan, 16)) rulePage++;
    if (ui.Button({ r.x + r.width - 24 - 240, footY, 240, 48 }, "SALVA ABILITÀ", Pal::Green, { 6, 30, 18, 255 }, 17)) {
        if (ruleIdx >= 0 && ruleIdx < (int)editDraft.scriptRules.size()) editDraft.scriptRules[ruleIdx] = ruleDraft; else if (editDraft.scriptRules.size() < 32) editDraft.scriptRules.push_back(ruleDraft);
        ruleEdit = false; SetToast("Abilità salvata!"); SND(SFX_WIN);
    }
}

void PallaGame::CodeModal() {
    ui.enabled = true;
    DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 3, 5, 12, 200 });
    Rectangle r = { W * 0.5f - 360, std::max(10.0f, H * 0.5f - 255), 720, std::min(510.0f, H - 20.0f) };
    ui.Panel(r, 22, { 16, 23, 42, 255 }, A(Pal::Cyan, 0.75f), 1.8f);
    ui.Text("Codice Completo Palla (Python o RULE:)", r.x + 24, r.y + 16, 20, Pal::Text, true);
    if (ui.Chip({ r.x + r.width - 210, r.y + 14, 186, 30 }, codePython ? "Vista: Python semplice" : "Vista: RULE:", Pal::Purple, true, 12.5f)) {
        ParsedBallScript ps = ParseAIScript(codeBuf);
        codePython = !codePython;
        if (codePython) {
            char hdr[260];
            std::snprintf(hdr, sizeof(hdr), "nome = \"%s\"\nhp = %d\ndanno = %d\nvelocita = %.2f\ntaglia = %.2f\ncolore = (%d,%d,%d)\naccento = (%d,%d,%d)\nmotivo = %d\nscia = %d\nstile = \"%s\"\ncontatto = %d\n",
                editDraft.name.c_str(), editDraft.hp, editDraft.dmg, editDraft.speedMult, editDraft.baseRadius,
                (int)editDraft.color.r, (int)editDraft.color.g, (int)editDraft.color.b,
                (int)editDraft.accentColor.r, (int)editDraft.accentColor.g, (int)editDraft.accentColor.b,
                editDraft.pattern, editDraft.trailStyle, editDraft.visualStyle.c_str(), editDraft.contactMode);
            codeBuf = std::string(hdr) + RulesToPython(ps.rules.empty() ? editDraft.scriptRules : ps.rules);
        } else {
            BallDef tmp = editDraft; if (!ps.rules.empty()) tmp.scriptRules = ps.rules;
            codeBuf = ScriptText(tmp);
        }
    }
    Rectangle box = { r.x + 24, r.y + 56, r.width - 48, r.height - 180 };
    ui.Panel(box, 12, { 10, 15, 28, 255 }, Pal::Border, 1.3f, false);
    ui.ScissorBegin({ box.x + 4, box.y + 4, box.width - 8, box.height - 8 });
    if (codeBuf.empty()) ui.Text("Scrivi o incolla qui codice Python o RULE:", box.x + 12, box.y + 12, 13.5f, Pal::Dim);
    else ui.Wrap(codeBuf + (((int)(globalTime * 2) & 1) ? "|" : ""), box.x + 12, box.y + 10, box.width - 24, 13.5f, Pal::Text, true);
    ui.ScissorEnd();
    if (ui.Click(box)) {
#ifdef __ANDROID__
        nativeTarget = 5; OpenNativeInputDialog("Codice palla (Python o RULE:)", codeBuf);
#endif
    }
    if (!codeErr.empty()) ui.Text(ui.Fit(codeErr, r.width - 48, 13.5f).c_str(), r.x + 24, box.y + box.height + 8, 13.5f, Pal::Red, true);
    float ty = box.y + box.height + 30;
    if (ui.Button({ r.x + 24, ty, 130, 36 }, "Copia", Pal::PanelHi, Pal::Text, 14)) { ClipSet(codeBuf); SetToast("Codice copiato!"); }
    if (ui.Button({ r.x + 162, ty, 140, 36 }, "Incolla testo", Pal::PanelHi, Pal::Text, 14)) { std::string c = ClipGet(); if (!c.empty()) { codeBuf = c; codeErr.clear(); } else SetToast("Appunti vuoti"); }
    if (ui.Button({ r.x + 310, ty, 140, 36 }, "Template Py3", Pal::PanelHi, Pal::Gold, 14)) { codeBuf = PyVmStarterTemplate(); codeErr.clear(); }
#ifdef __ANDROID__
    if (ui.Button({ r.x + 458, ty, 140, 36 }, "Tastiera", Pal::Blue, WHITE, 14)) { nativeTarget = 5; OpenNativeInputDialog("Codice palla", codeBuf); }
#endif
    float fy = r.y + r.height - 58;
    if (ui.Button({ r.x + 24, fy, 150, 44 }, "Chiudi", Pal::PanelHi, Pal::Text, 16)) codeOpen = false;
    if (ui.Button({ r.x + r.width - 264, fy, 240, 44 }, "APPLICA ALLA PALLA", Pal::Green, { 6, 30, 18, 255 }, 16)) {`n        if (codeBuf.find("def on_") != std::string::npos) {`n            std::string pe; if (!PyVmCheckCode(codeBuf, pe)) { codeErr = pe; SND(SFX_KO); return; }`n            editDraft.pyCode = codeBuf; codeOpen = false; codeErr.clear(); SetToast("Script Python 3 salvato!"); SND(SFX_WIN); return;`n        }
        ParsedBallScript ps = ParseAIScript(codeBuf);
        if (!ps.rules.empty() || !ps.name.empty() || codeBuf.find_first_not_of(" \n\r\t") == std::string::npos) {
            if (HasKeyLine(codeBuf, "NAME") || HasKeyLine(codeBuf, "NOME")) editDraft.name = ps.name;
            if (HasKeyLine(codeBuf, "HP") || HasKeyLine(codeBuf, "VITA")) editDraft.hp = ps.hp;
            if (HasKeyLine(codeBuf, "DMG") || HasKeyLine(codeBuf, "DANNO")) editDraft.dmg = ps.dmg;
            if (HasKeyLine(codeBuf, "SPEED") || HasKeyLine(codeBuf, "VELOCITA")) editDraft.speedMult = ps.speed;
            if (HasKeyLine(codeBuf, "SIZE") || HasKeyLine(codeBuf, "TAGLIA")) editDraft.baseRadius = ps.size;
            if (HasKeyLine(codeBuf, "COLOR") || HasKeyLine(codeBuf, "COLORE")) editDraft.color = ps.color;
            if (HasKeyLine(codeBuf, "ACCENT") || HasKeyLine(codeBuf, "ACCENTO")) editDraft.accentColor = ps.accentColor;
            if (HasKeyLine(codeBuf, "PATTERN") || HasKeyLine(codeBuf, "MOTIVO")) editDraft.pattern = ps.pattern;
            if (HasKeyLine(codeBuf, "TRAIL") || HasKeyLine(codeBuf, "SCIA")) editDraft.trailStyle = ps.trailStyle;
            if (HasKeyLine(codeBuf, "STYLE") || HasKeyLine(codeBuf, "STILE")) editDraft.visualStyle = ps.style;
            if (HasKeyLine(codeBuf, "CONTACT") || HasKeyLine(codeBuf, "CONTATTO")) editDraft.contactMode = ps.contactMode;
            if (HasKeyLine(codeBuf, "SHIELD") || HasKeyLine(codeBuf, "SCUDO")) editDraft.shield = ps.shield;
            if (HasKeyLine(codeBuf, "REGEN") || HasKeyLine(codeBuf, "RIGENERAZIONE")) editDraft.regen = ps.regen;
            if (HasKeyLine(codeBuf, "REFLECT") || HasKeyLine(codeBuf, "RIFLESSO")) editDraft.reflect = ps.reflect;
            if (HasKeyLine(codeBuf, "LIFESTEAL") || HasKeyLine(codeBuf, "RUBAVITA")) editDraft.lifesteal = ps.lifesteal;
            editDraft.power = 1.0f;
            editDraft.scriptRules = ps.rules; codeOpen = false; codeErr.clear();
            SetToast(ps.warnings.empty() ? "Codice applicato!" : "Applicato (" + std::to_string(ps.warnings.size()) + " righe ignorate)"); SND(SFX_WIN);
        } else { codeErr = "Nessuna riga valida riconosciuta. Controlla la guida sintassi."; SND(SFX_KO); }
    }
}

void PallaGame::SyntaxModal() {
    ui.enabled = true;
    DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 3, 5, 12, 210 });
    Rectangle r = { W * 0.5f - 360, std::max(10.0f, H * 0.5f - 255), 720, std::min(510.0f, H - 20.0f) };
    ui.Panel(r, 22, { 16, 23, 42, 255 }, A(Pal::Gold, 0.75f), 1.8f);
    ui.Text("Guida rapida linguaggio Python / Semplice", r.x + 24, r.y + 16, 21, Pal::Gold, true);
    static const char* doc =
        "Statistiche (tutte opzionali):\n"
        "  nome = \"Tempesta\"   hp = 160   danno = 12   velocita = 1.3   taglia = 1.15\n"
        "  colore = (120,80,255)   accento = (255,220,40)   motivo = 1   scia = 3   contatto = 1\n"
        "  stile = \"crown\" (blade/axe/spear/mg/orbit/cactus/lightwing/shackles/zone/crown/halo/horns/shield_ring/saw/staff/snake)\n\n"
        "Trigger: ogni(2.0):   sul_muro():   al_colpo():   se_colpita():   all_inizio():\n"
        "  se_uccide():   colpo_proiettile():   rottura_scudo():   quando(\"hppct < 40\", una_volta=1):\n\n"
        "Azioni speciali:\n"
        "  proiettili(danno=8, quantita=3, velocita=14, rimbalzi=2, insegue=1)\n"
        "  missili_esplosivi(danno=10, quantita=2, raggio=2.5) | meteora(danno=12, quantita=3, raggio=2.5)\n"
        "  fulmine(danno=9, quantita=3, durata=0.6) | buco_nero(x=\"ex\", y=\"ey\", danno=5, durata=3, raggio=3, forza=14)\n"
        "  ferma_tempo(durata=2) | scudo_esplosivo(danno=30, raggio=3.5) | aura_vampira(danno=6, raggio=3.5)\n"
        "  gigante(danno=8, durata=5, raggio=1.5) | clone_specchio(quantita=1, danno=40) | ruba_abilita()";
    ui.Wrap(doc, r.x + 24, r.y + 52, r.width - 48, 13.0f, Pal::Text, true);
    if (ui.Button({ r.x + r.width - 184, r.y + r.height - 58, 160, 44 }, "Chiudi", Pal::PanelHi, Pal::Text, 16)) syntaxOpen = false;
}

void PallaGame::BtSendInput(Vector2 mv, float aim, bool fire) {
    static float t = 0; t += frameDt; if (t < 0.05f && !fire) return; t = 0;
    char b[96]; std::snprintf(b, sizeof(b), "IN:%.2f:%.2f:%.2f:%d", mv.x, mv.y, aim, fire ? 1 : 0);
    NativeBtSend(b);
}
void PallaGame::BtSendState() {
    if (activeMatch.fighters.size() < 2) return;
    const auto& f0 = activeMatch.fighters[0]; const auto& f1 = activeMatch.fighters[1];
    char b[256];
    std::snprintf(b, sizeof(b), "S:%.2f:%d:%d:%.2f:%.2f:%d:%.2f:%.2f:%.2f:%d:%.2f",
        activeMatch.time, activeMatch.ended ? 1 : 0, activeMatch.winnerTeam,
        f0.pos.x, f0.pos.y, f0.hp, f0.look, f1.pos.x, f1.pos.y, f1.hp, f1.look);
    NativeBtSend(b);
}
void PallaGame::BtHandleNet(float dt) {
    (void)dt;
    std::string st = NativeBtStatus();
    if (st.rfind("CONNECTED:", 0) != 0 && btActive) {
        btActive = false; SetToast("Connessione Bluetooth persa"); Go(GameState::LOBBY); return;
    }
    std::string line;
    while (NativeBtPoll(line)) {
        if (line.rfind("ROUND:", 0) == 0 && !btIsHost) {
            int md = 0, mut = 0; char eid[64] = "blade";
            if (std::sscanf(line.c_str() + 6, "%d:%d:%63s", &md, &mut, eid) >= 2) { mode = (GameMode)md; roundMut = mut; PrepareNextRound(); }
        } else if (line == "LAUNCH" && !btIsHost && state == GameState::AIM) { LaunchRound(); }
        else if (line.rfind("BALL:", 0) == 0) {
            std::string id = line.substr(5);
            if (btIsHost) { btClientBallId = id; btClientReady = true; if (btHostReady && selectedPrimary) { p2Ball = FindBallById(id); BeginAimPhase(); } }
            else { btClientBallId = id; btHostReady = true; if (btClientReady && selectedPrimary) { p2Ball = FindBallById(id); BeginAimPhase(); } }
        } else if (line.rfind("IN:", 0) == 0 && btIsHost && state == GameState::ARENA && activeMatch.fighters.size() > 1) {
            float mx = 0, my = 0, ang = 0; int fr = 0;
            if (std::sscanf(line.c_str() + 3, "%f:%f:%f:%d", &mx, &my, &ang, &fr) == 4) activeMatch.BrawlControl(1, { mx, my }, ang, fr != 0, &audio, soundOn);
        } else if (line.rfind("S:", 0) == 0 && !btIsHost && state == GameState::ARENA && activeMatch.fighters.size() >= 2) {
            float tm = 0, x0 = 0, y0 = 0, l0 = 0, x1 = 0, y1 = 0, l1 = 0; int en = 0, wn = -1, h0 = 100, h1 = 100;
            if (std::sscanf(line.c_str() + 2, "%f:%d:%d:%f:%f:%d:%f:%f:%f:%d:%f", &tm, &en, &wn, &x0, &y0, &h0, &l0, &x1, &y1, &h1, &l1) >= 11) {
                activeMatch.time = tm; activeMatch.fighters[0].pos = { x0, y0 }; activeMatch.fighters[0].hp = h0; activeMatch.fighters[0].look = l0;
                activeMatch.fighters[1].pos = { x1, y1 }; activeMatch.fighters[1].hp = h1; activeMatch.fighters[1].look = l1;
                if (en && !activeMatch.ended) { activeMatch.ended = true; activeMatch.winnerTeam = wn; }
            }
        }
    }
}
void PallaGame::BtModal() {
    ui.enabled = true;
    DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 3, 5, 12, 200 });
    Rectangle r = { W * 0.5f - 320, std::max(12.0f, H * 0.5f - 245), 640, 490 };
    ui.Panel(r, 22, { 16, 23, 42, 255 }, A(Pal::Blue, 0.8f), 1.8f);
    ui.Text("Battaglia Bluetooth PvP (2 Telefoni)", r.x + 24, r.y + 18, 22, Pal::Text, true);
    if (!NativeBtAvailable()) {
        ui.Wrap("Il multiplayer Bluetooth classico (RFCOMM) è attivo nella build Android tra 2 telefoni.", r.x + 24, r.y + 70, r.width - 48, 16, Pal::Muted);
        if (ui.Button({ r.x + r.width - 184, r.y + r.height - 62, 160, 46 }, "Chiudi", Pal::PanelHi, Pal::Text, 16)) btOpen = false;
        return;
    }
    std::string st = NativeBtStatus(); bool conn = st.rfind("CONNECTED:", 0) == 0;
    ui.Text(("Stato: " + st).c_str(), r.x + 24, r.y + 52, 15, conn ? Pal::Green : Pal::Cyan, true);
    float y = r.y + 84;
    if (ui.Button({ r.x + 24, y, 185, 42 }, "Ospita Partita (Host)", Pal::Green, { 6, 30, 18, 255 }, 14.5f)) { btIsHost = true; NativeBtHost(); }
    if (ui.Button({ r.x + 218, y, 185, 42 }, "Rendi Visibile 120s", Pal::PanelHi, Pal::Gold, 14.5f)) NativeBtDiscoverable();
    if (ui.Button({ r.x + 412, y, r.width - 436, 42 }, "Aggiorna Associati", Pal::PanelHi, Pal::Text, 14.5f)) {
        btPaired.clear(); std::istringstream is(NativeBtPaired()); std::string l;
        while (std::getline(is, l)) { size_t p = l.find('|'); if (p != std::string::npos) btPaired.push_back({ l.substr(0, p), l.substr(p + 1) }); }
    }
    Rectangle list = { r.x + 24, y + 54, r.width - 48, 210 };
    ui.Panel(list, 12, { 12, 18, 34, 255 }, Pal::Border, 1.2f, false);
    if (btPaired.empty()) ui.Wrap("Associa prima i due telefoni nelle Impostazioni Bluetooth di Android, poi tocca 'Aggiorna Associati'.", list.x + 14, list.y + 14, list.width - 28, 14, Pal::Dim);
    for (size_t i = 0; i < btPaired.size() && i < 4; i++) {
        Rectangle dr = { list.x + 10, list.y + 10 + i * 48.0f, list.width - 20, 42 };
        if (ui.Button(dr, ("Connetti a: " + btPaired[i].first + " (" + btPaired[i].second + ")").c_str(), Pal::PanelHi, Pal::Cyan, 14)) { btIsHost = false; NativeBtConnect(btPaired[i].second); }
    }
    float fy = r.y + r.height - 64;
    if (conn) {
        if (ui.Chip({ r.x + 24, fy - 46, 190, 34 }, mode == GameMode::MODE_BRAWL ? "Modo: Brawl Arena" : "Modo: 1v1 Classico", Pal::Purple, true, 14)) mode = (mode == GameMode::MODE_BRAWL) ? GameMode::MODE_1V1 : GameMode::MODE_BRAWL;
        if (btIsHost && ui.Button({ r.x + 226, fy - 46, r.width - 250, 34 }, "AVVIA PARTITA BLUETOOTH!", Pal::Green, { 6, 30, 18, 255 }, 15)) { btActive = true; btOpen = false; twoPlayer = false; StartNewMatch(); return; }
        if (!btIsHost) { btActive = true; ui.Text("Connesso! Attendi che l'Host avvii la partita...", r.x + 226, fy - 38, 14, Pal::Green, true); }
    }
    if (ui.Button({ r.x + 24, fy, 170, 46 }, "Disconnetti", { 120, 32, 48, 255 }, WHITE, 15)) { NativeBtDisconnect(); btActive = false; }
    if (ui.Button({ r.x + r.width - 184, fy, 160, 46 }, "Chiudi", Pal::PanelHi, Pal::Text, 16)) btOpen = false;
}