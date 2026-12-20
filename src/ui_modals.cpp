#include "game.hpp"
#include "py_vm.hpp"
#include "render.hpp"
#include "ui_helpers.hpp"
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
        std::string r; try { r = NativeNetDiagnose(); } catch (...) { r = "Errore test rete."; }
        { std::lock_guard<std::mutex> lk(g_diagMx); g_diagText = r; }
        g_diagBusy.store(false);
    }).detach();
}

void PallaGame::DiagModal() {
    ui.enabled = true; DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 3, 5, 10, 210 });
    Rectangle r = { W * 0.5f - 270, H * 0.5f - 170, 540, 340 }; ui.Panel(r, 4, Pal::Panel, Pal::Cyan, 2.0f);
    ui.Text("TEST DELLA RETE", r.x + 24, r.y + 18, 20, Pal::Cyan, true);
    std::string t; { std::lock_guard<std::mutex> lk(g_diagMx); t = g_diagText; }
    bool busy = g_diagBusy.load();
    if (busy) ui.Text("Controllo in corso...", r.x + 24, r.y + 68, 16, Pal::Cyan);
    else ui.Wrap(t.empty() ? "Nessun risultato." : t, r.x + 24, r.y + 64, r.width - 48, 15, Pal::Text, true, false, 8);
    if (ui.Button({ r.x + 24, r.y + r.height - 62, 180, 44 }, "RIPROVA", Pal::Cyan, Color{ 4, 14, 18, 255 }, 15, busy)) StartDiag();
    if (ui.Button({ r.x + r.width - 174, r.y + r.height - 62, 150, 44 }, "CHIUDI", Pal::PanelHi, Pal::Text, 15)) diagOpen = false;
}

void PallaGame::KeyModal() {
    ui.enabled = true; bool busy = aiBusy.load();
    DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 3, 5, 10, 210 });
    Rectangle r = { W * 0.5f - 280, std::max(14.0f, H * 0.5f - 220), 560, 440 }; ui.Panel(r, 4, Pal::Panel, Pal::Cyan, 2.0f);
    ui.Text("GEMINI API KEY", r.x + 24, r.y + 18, 20, Pal::Cyan, true);
    ui.Wrap("Incolla la chiave gratuita da aistudio.google.com/apikey oppure usa l'AI Locale offline.", r.x + 24, r.y + 50, r.width - 48, 13.5f, Pal::Muted);
    Rectangle f = { r.x + 24, r.y + 104, r.width - 48, 48 };
    ui.Panel(f, 4, Pal::PanelHi, Pal::Border, 1.4f, false);
    std::string shown = modalKey.size() > 10 ? std::string(14, '*') + modalKey.substr(modalKey.size() - 6) : modalKey;
    if (shown.empty()) ui.Text("Incolla qui la chiave...", f.x + 12, f.y + 14, 15, Pal::Dim); else ui.Text(shown.c_str(), f.x + 12, f.y + 14, 15, Pal::Text);
    if (ui.Click(f)) {
#ifdef __ANDROID__
        nativeTarget = 2; OpenNativeInputDialog("Incolla la Gemini API Key", modalKey);
#endif
    }
    if (ui.Button({ r.x + 24, f.y + 62, 150, 38 }, "INCOLLA", Pal::PanelHi, Pal::Text, 14)) { modalKey = SanitizeApiKey(ClipGet()); modalError.clear(); }
    if (ui.Button({ r.x + 184, f.y + 62, 160, 38 }, "OTTIENI KEY", Pal::Blue, WHITE, 14)) OpenURL("https://aistudio.google.com/apikey");
    if (ui.Button({ r.x + 354, f.y + 62, r.width - 378, 38 }, "CANCELLA", Pal::PanelHi, Pal::Red, 14)) { modalKey.clear(); modalError.clear(); }
    if (!modalError.empty()) ui.Wrap(modalError, r.x + 24, f.y + 112, r.width - 48, 13, Pal::Pink, true, false, 4);
    float fy = r.y + r.height - 68;
    if (ui.Button({ r.x + 24, fy - 46, r.width - 48, 38 }, "USA AI LOCALE (0ms) SENZA API KEY", Pal::PanelHi, Pal::Green, 14)) { aiMode = 2; AiSetMode(2); WriteKey(); keyModal = false; }
    if (ui.Button({ r.x + 24, fy, 150, 46 }, "CHIUDI", Pal::PanelHi, Pal::Text, 15)) keyModal = false;
    if (ui.Button({ r.x + 184, fy, r.width - 208, 46 }, busy ? "VERIFICA..." : "VERIFICA E SALVA", Pal::Cyan, Color{ 4, 14, 18, 255 }, 16, busy || modalKey.empty())) StartAiJob(AiJob::VERIFY);
}

namespace {
enum { P_AMT=1, P_CNT=2, P_DUR=4, P_RAD=8, P_SPD=16, P_BNC=32, P_HOME=64, P_PIERCE=128, P_TRACK=256, P_WH=512, P_VAR=1024, P_IGN=2048 };
struct ActUi { const char* name; const char* label; int cat; int params; };
const ActUi kActs[] = {
    {"PROJ","Proiettili",0,P_AMT|P_CNT|P_SPD|P_RAD|P_BNC|P_HOME|P_PIERCE},
    {"HOMING_MISSILE","Missili esplosivi",0,P_AMT|P_CNT|P_SPD|P_RAD},
    {"LASER","Laser rimbalzanti",0,P_AMT|P_CNT|P_BNC},
    {"CHAIN_LIGHTNING","Fulmine a catena",0,P_AMT|P_CNT|P_DUR},
    {"ULTRA_BEAM","Raggio continuo",0,P_AMT|P_DUR|P_BNC|P_TRACK},
    {"METEOR","Pioggia meteore",0,P_AMT|P_CNT|P_RAD},
    {"DAMAGE","Danno diretto",0,P_AMT|P_IGN},
    {"EXPLODE","Esplosione",0,P_AMT|P_RAD},
    {"SHOCKWAVE","Onda d'urto",0,P_AMT|P_RAD},
    {"HEAL","Cura",1,P_AMT}, {"CLEANSE_HEAL","Purifica+Cura",1,P_AMT},
    {"STEAL_HP","Ruba vita",1,P_AMT}, {"VAMPIRIC_AURA","Aura vampirica",1,P_AMT|P_RAD},
    {"SHIELD_BURST","Scudo+Onda",1,P_AMT|P_RAD}, {"ADD_STAT","Potenzia stat",1,P_AMT},
    {"ORBIT_SAW","+Lame",1,P_CNT}, {"GIANT_MODE","Gigante",1,P_AMT|P_DUR|P_RAD},
    {"TELEPORT","Teletrasporto",2,0}, {"SWAP_POS","Scambia pos",2,0}, {"DASH","Scatto",2,P_SPD},
    {"STUN","Stordimento",3,P_DUR}, {"SLOW","Rallenta",3,P_DUR}, {"CONFUSE","Confusione",3,P_DUR},
    {"POISON","Veleno",3,P_AMT|P_DUR}, {"PULL","Attira",3,P_SPD}, {"PUSH","Respingi",3,P_SPD},
    {"MAGNET_FIELD","Magnete",3,P_RAD|P_SPD}, {"TIME_SCALE","Ferma tempo",3,P_AMT|P_DUR},
    {"GRAVITY_FLIP","Gravità",3,P_DUR}, {"FREEZE_PROJ","Cancella spari",3,0},
    {"BLACK_HOLE","Buco nero",4,P_AMT|P_DUR|P_RAD|P_SPD}, {"WALL_BARRIER","Muro",4,P_DUR|P_WH|P_BNC},
    {"HAZARD","Trappola",4,P_AMT|P_DUR|P_RAD}, {"SPAWN_MINION","Cloni",4,P_AMT|P_CNT},
    {"MIRROR_CLONE","Clone specchio",4,P_AMT|P_CNT}, {"SPAWN_TURRET","Torretta",4,P_AMT|P_DUR},
    {"STEAL_ABILITY","Ruba abilità",5,0}, {"SET_VAR","Variabile",5,P_AMT|P_VAR}, {"DRAW_FX","Testo FX",5,0},
};
const int kNumActs = (int)(sizeof(kActs) / sizeof(kActs[0]));
const char* kCatN[6] = { "Attacco","Cura/Buff","Movimento","Controllo","Zone/Evoca","Speciali" };
const char* kTrigN[10] = { "Inizio","Ogni s","Sempre","Sul muro","Al colpo","Se colpita","Se uccide","Quando..","Sparo hit","Scudo rotto" };
std::string FNum(float v, bool i) { char b[24]; if (i) std::snprintf(b, sizeof(b), "%d", (int)std::lround(v)); else std::snprintf(b, sizeof(b), "%.2f", v); return b; }
}

void PallaGame::OpenRuleEditor(int idx) {
    ruleIdx = idx; rulePage = 0; ruleTextTarget = 0;
    if (idx >= 0 && idx < (int)editDraft.scriptRules.size()) ruleDraft = editDraft.scriptRules[idx];
    else { ruleDraft = ScriptRule{}; ruleDraft.trig = VmTrig::EVERY; ruleDraft.interval = "2"; ruleDraft.act = VmAct::PROJ; }
    ruleCat = 0; ruleEdit = true; SND(SFX_CLICK);
}

void PallaGame::RuleEditorModal() {
    ui.enabled = true; DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 3, 5, 10, 210 });
    Rectangle r = { W * 0.5f - 340, std::max(10.0f, H * 0.5f - 255), 680, std::min(510.0f, H - 20.0f) };
    ui.Panel(r, 4, Pal::Panel, Pal::Green, 2.0f);
    ui.Text(ui.Fit(RuleSummary(ruleDraft), r.width - 44, 16, true).c_str(), r.x + 22, r.y + 16, 16, Pal::Cyan, true);
    static const char* pgs[3] = { "1 QUANDO", "2 COSA FA", "3 VALORI" };
    float tw = (r.width - 44 - 16) / 3.0f;
    for (int i = 0; i < 3; i++) if (ui.Chip({ r.x + 22 + i * (tw + 8), r.y + 46, tw, 30 }, pgs[i], Pal::Green, rulePage == i, 13)) rulePage = i;
    float x = r.x + 22, w = r.width - 44, y = r.y + 92;
    if (rulePage == 0) {
        float cw = (w - 32) / 5.0f;
        for (int i = 0; i < 10; i++) if (ui.Chip({ x + (i % 5) * (cw + 8), y + (i / 5) * 36.0f, cw, 30 }, kTrigN[i], Pal::Cyan, (int)ruleDraft.trig == i, 11.5f)) ruleDraft.trig = (VmTrig)i;
        y += 88;
        if (ruleDraft.trig == VmTrig::EVERY) { float iv = std::max(0.05f, std::strtof(ruleDraft.interval.c_str(), nullptr)); bool ch=false; iv = StatRow(801, "OGNI QUANTI SECONDI", iv, 0.05f, 30.0f, 0.1f, 15.0f, 0.1f, "%.2f", Pal::Cyan, { x, y, w, 60 }, false, &ch); if (ch) ruleDraft.interval = FNum(iv, false); }
        if (ruleDraft.trig == VmTrig::WHEN) { ui.Text(("Condizione: " + ruleDraft.cond).c_str(), x, y + 10, 15, Pal::Gold); if (ui.Button({ x + w - 160, y, 160, 32 }, "MODIFICA", Pal::PanelHi, Pal::Gold, 13)) { ruleTextTarget = 1; nativeTarget = 6; OpenNativeInputDialog("Condizione", ruleDraft.cond); } }
        if (ui.Chip({ x, y + 80, 210, 32 }, ruleDraft.once ? "Una volta: SÌ" : "Una volta: NO", Pal::Gold, ruleDraft.once, 13)) ruleDraft.once = !ruleDraft.once;
    } else if (rulePage == 1) {
        float cw3 = (w - 16) / 3.0f;
        for (int i = 0; i < 6; i++) if (ui.Chip({ x + (i % 3) * (cw3 + 8), y + (i / 3) * 34.0f, cw3, 28 }, kCatN[i], Pal::Pink, ruleCat == i, 12)) ruleCat = i;
        y += 82;
        std::vector<int> idxs; for (int i = 0; i < kNumActs; i++) if (kActs[i].cat == ruleCat) idxs.push_back(i);
        for (size_t k = 0; k < idxs.size(); k++) {
            const ActUi& a = kActs[idxs[k]];
            if (ui.Chip({ x + (k % 3) * (cw3 + 8), y + (k / 3) * 36.0f, cw3, 30 }, a.label, Pal::Cyan, ruleDraft.act == ParseActName(a.name), 12)) ruleDraft.act = ParseActName(a.name);
        }
    } else {
        float colW = (w - 20) / 2.0f; bool ch = false;
        float a = std::strtof(ruleDraft.amt.c_str(), nullptr); a = StatRow(811, "DANNO / VALORE", a, 0, 500, 0, 200, 1, "%.0f", Pal::Gold, { x, y, colW, 58 }, true, &ch); if (ch) ruleDraft.amt = FNum(a, true);
        float c = std::strtof(ruleDraft.cnt.c_str(), nullptr); c = StatRow(812, "QUANTITÀ", c, 1, 36, 1, 20, 1, "%.0f", Pal::Cyan, { x + colW + 20, y, colW, 58 }, true, &ch); if (ch) ruleDraft.cnt = FNum(c, true);
        float d = std::strtof(ruleDraft.dur.c_str(), nullptr); d = StatRow(813, "DURATA (s)", d, 0.1f, 30, 0.2f, 15, 0.2f, "%.1f", Pal::Green, { x, y + 66, colW, 58 }, false, &ch); if (ch) ruleDraft.dur = FNum(d, false);
        float rd = std::strtof(ruleDraft.rad.c_str(), nullptr); rd = StatRow(814, "RAGGIO", rd, 0.2f, 15, 0.2f, 10, 0.2f, "%.1f", Pal::Pink, { x + colW + 20, y + 66, colW, 58 }, false, &ch); if (ch) ruleDraft.rad = FNum(rd, false);
        float sp = std::strtof(ruleDraft.spd.c_str(), nullptr); sp = StatRow(815, "VELOCITÀ / FORZA", sp, -60, 60, 1, 40, 1, "%.0f", Pal::Blue, { x, y + 132, colW, 58 }, true, &ch); if (ch) ruleDraft.spd = FNum(sp, true);
        float bn = (float)ruleDraft.bnc; bn = StatRow(816, "RIMBALZI", bn, 0, 12, 0, 12, 1, "%.0f", Pal::Cyan, { x + colW + 20, y + 132, colW, 58 }, true, &ch); if (ch) ruleDraft.bnc = (int)bn;
        if (ui.Chip({ x, y + 206, 180, 32 }, ruleDraft.homing ? "Insegue: SÌ" : "Insegue: NO", Pal::Green, ruleDraft.homing, 12.5f)) ruleDraft.homing = !ruleDraft.homing;
        if (ui.Chip({ x + 190, y + 206, 180, 32 }, ruleDraft.pierce ? "Trapassa: SÌ" : "Trapassa: NO", Pal::Cyan, ruleDraft.pierce, 12.5f)) ruleDraft.pierce = !ruleDraft.pierce;
        if (ui.Chip({ x + 380, y + 206, 180, 32 }, ruleDraft.ignoreShield ? "Ignora scudo: SÌ" : "Ignora scudo: NO", Pal::Gold, ruleDraft.ignoreShield, 12.5f)) ruleDraft.ignoreShield = !ruleDraft.ignoreShield;
    }
    float fy = r.y + r.height - 58;
    if (ui.Button({ r.x + 22, fy, 150, 42 }, "ANNULLA", Pal::PanelHi, Pal::Text, 15)) ruleEdit = false;
    if (rulePage < 2 && ui.Button({ r.x + r.width / 2 - 75, fy, 150, 42 }, "AVANTI", Pal::PanelHi, Pal::Cyan, 15)) rulePage++;
    if (ui.Button({ r.x + r.width - 232, fy, 210, 42 }, "SALVA ABILITÀ", Pal::Green, Color{ 4, 14, 10, 255 }, 15)) {
        if (ruleIdx >= 0 && ruleIdx < (int)editDraft.scriptRules.size()) editDraft.scriptRules[ruleIdx] = ruleDraft;
        else if (editDraft.scriptRules.size() < 32) editDraft.scriptRules.push_back(ruleDraft);
        ruleEdit = false; SND(SFX_WIN);
    }
}

void PallaGame::CodeModal() {
    ui.enabled = true; DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 3, 5, 10, 215 });
    Rectangle r = { W * 0.5f - 360, std::max(10.0f, H * 0.5f - 255), 720, std::min(510.0f, H - 20.0f) };
    ui.Panel(r, 4, Pal::Panel, Pal::Cyan, 2.0f);
    ui.GlitchText("CODICE_PYTHON_3", r.x + 24, r.y + 16, 20, Pal::Cyan, globalTime);
    Rectangle box = { r.x + 24, r.y + 54, r.width - 48, r.height - 178 };
    ui.Panel(box, 4, Pal::PanelHi, Pal::Border, 1.3f, false);
    ui.ScissorBegin({ box.x + 4, box.y + 4, box.width - 8, box.height - 8 });
    if (codeBuf.empty()) ui.Text("Tocca 'Template Py3' o scrivi codice Python 3...", box.x + 12, box.y + 12, 13.5f, Pal::Dim);
    else ui.Wrap(codeBuf + (((int)(globalTime * 2) & 1) ? "|" : ""), box.x + 12, box.y + 10, box.width - 24, 13, Pal::Text, true);
    ui.ScissorEnd();
    if (ui.Click(box)) {
#ifdef __ANDROID__
        nativeTarget = 5; OpenNativeInputDialog("Script Python 3 (PocketPy)", codeBuf);
#endif
    }
    if (!codeErr.empty()) ui.Wrap(codeErr, r.x + 24, box.y + box.height + 6, r.width - 48, 12.5f, Pal::Pink, true, false, 2);
    float ty = box.y + box.height + 34;
    if (ui.Button({ r.x + 24, ty, 118, 34 }, "COPIA", Pal::PanelHi, Pal::Text, 13)) { ClipSet(codeBuf); SetToast("Copiato!"); }
    if (ui.Button({ r.x + 150, ty, 118, 34 }, "INCOLLA", Pal::PanelHi, Pal::Text, 13)) { std::string c = ClipGet(); if (!c.empty()) { codeBuf = c; codeErr.clear(); } }
    if (ui.Button({ r.x + 276, ty, 150, 34 }, "TEMPLATE PY3", Pal::PanelHi, Pal::Gold, 13)) { codeBuf = PyVmStarterTemplate(); codeErr.clear(); }
#ifdef __ANDROID__
    if (ui.Button({ r.x + 434, ty, 130, 34 }, "TASTIERA", Pal::Blue, WHITE, 13)) { nativeTarget = 5; OpenNativeInputDialog("Script Python 3", codeBuf); }
#endif
    float fy = r.y + r.height - 56;
    if (ui.Button({ r.x + 24, fy, 150, 42 }, "CHIUDI", Pal::PanelHi, Pal::Text, 15)) codeOpen = false;
    if (ui.Button({ r.x + r.width - 254, fy, 230, 42 }, "APPLICA ALLA PALLA", Pal::Cyan, Color{ 4, 14, 18, 255 }, 15)) {
        if (codeBuf.find("def on_") != std::string::npos) {
            std::string pe; if (!PyVmCheckCode(codeBuf, pe)) { codeErr = pe; SND(SFX_KO); return; }
            editDraft.pyCode = codeBuf; codeOpen = false; codeErr.clear(); SetToast("Script Python 3 salvato!"); SND(SFX_WIN); return;
        }
        ParsedBallScript ps = ParseAIScript(codeBuf);
        if (!ps.rules.empty() || !ps.name.empty() || codeBuf.find_first_not_of(" \n\r\t") == std::string::npos) {
            if (HasKeyLine(codeBuf, "NAME") || HasKeyLine(codeBuf, "NOME")) editDraft.name = ps.name;
            if (HasKeyLine(codeBuf, "HP") || HasKeyLine(codeBuf, "VITA")) editDraft.hp = ps.hp;
            if (HasKeyLine(codeBuf, "DMG") || HasKeyLine(codeBuf, "DANNO")) editDraft.dmg = ps.dmg;
            if (HasKeyLine(codeBuf, "SPEED") || HasKeyLine(codeBuf, "VELOCITA")) editDraft.speedMult = ps.speed;
            if (HasKeyLine(codeBuf, "SIZE") || HasKeyLine(codeBuf, "TAGLIA")) editDraft.baseRadius = ps.size;
            if (HasKeyLine(codeBuf, "COLOR") || HasKeyLine(codeBuf, "COLORE")) editDraft.color = ps.color;
            if (HasKeyLine(codeBuf, "STYLE") || HasKeyLine(codeBuf, "STILE")) editDraft.visualStyle = ps.style;
            if (HasKeyLine(codeBuf, "CONTACT") || HasKeyLine(codeBuf, "CONTATTO")) editDraft.contactMode = ps.contactMode;
            editDraft.power = 1.0f; editDraft.scriptRules = ps.rules; codeOpen = false; codeErr.clear(); SetToast("Regole applicate!"); SND(SFX_WIN);
        } else { codeErr = "Usa 'Template Py3' o regole RULE:/Python valide."; SND(SFX_KO); }
    }
}

void PallaGame::SyntaxModal() {
    ui.enabled = true; DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 3, 5, 10, 215 });
    Rectangle r = { W * 0.5f - 330, H * 0.5f - 220, 660, 440 }; ui.Panel(r, 4, Pal::Panel, Pal::Gold, 2.0f);
    ui.Text("CALLBACK PYTHON 3 (POCKETPY)", r.x + 24, r.y + 18, 20, Pal::Gold, true);
    static const char* doc =
        "Funzioni che puoi definire nella tua palla:\n"
        "  def on_start(me):               # inizio partita\n"
        "  def on_update(me, foe, dt):     # ogni frame\n"
        "  def on_wall(me, foe):           # rimbalzo muro\n"
        "  def on_hit(me, foe):            # urto con nemico\n"
        "  def on_hurt(me, foe):           # subisci danno\n"
        "  def on_proj_hit(me, foe):       # colpo a segno\n"
        "  def on_shield_break(me, foe):   # scudo rotto\n\n"
        "Azioni disponibili:\n"
        "  spawn_proj, laser, ultra_beam, black_hole, wall, gravity, time_scale,\n"
        "  teleport, swap_pos, dash, stun, slow, confuse, poison, explode,\n"
        "  shockwave, meteor, chain_lightning, spawn_minion, spawn_turret,\n"
        "  hazard, pull, push, magnet, damage, heal, steal_hp, add_shield,\n"
        "  add_stat, clear_projectiles, steal_ability, cleanse_heal, giant_mode,\n"
        "  show_text, angle_to(a, b), dist_to(a, b)";
    ui.Wrap(doc, r.x + 24, r.y + 54, r.width - 48, 13.5f, Pal::Text, true);
    if (ui.Button({ r.x + r.width - 174, r.y + r.height - 56, 150, 42 }, "CHIUDI", Pal::PanelHi, Pal::Text, 15)) syntaxOpen = false;
}