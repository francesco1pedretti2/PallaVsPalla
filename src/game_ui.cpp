// Flusso di gioco, salvataggi, studio AI e tutte le schermate (UI immediate-mode: layout e click in un solo punto).
#include "game.hpp"
#include "local_llm.hpp"
#include "render.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <cctype>
#include <fstream>
#include <functional>
#include <sstream>

#define SND(id) Audio_Play(&audio, id, soundOn)


// Appunti: PC = raylib, Android = ponte JNI (raylib li ignora su Android).
static std::string ClipGet() {
#ifdef __ANDROID__
    return NativeClipboardGet();
#else
    const char* c = GetClipboardText(); return c ? std::string(c) : std::string();
#endif
}
static void ClipSet(const std::string& s) {
#ifdef __ANDROID__
    NativeClipboardSet(s);
#else
    SetClipboardText(s.c_str());
#endif
}

static Rarity SuggestRarity(float wr) {   // soglie misurate sulle 48 palle originali (proporzioni 9/9/9/9/7/5)
    static const float cut[5] = { 0.425f, 0.475f, 0.525f, 0.575f, 0.625f }; int r = 0; while (r < 5 && wr >= cut[r]) r++; return (Rarity)r;
}
static char TierLetter(float wr) { return wr >= 0.65f ? 'S' : (wr >= 0.57f ? 'A' : (wr >= 0.50f ? 'B' : (wr >= 0.43f ? 'C' : 'D'))); }
static Color TierColor(char t) { switch (t) { case 'S': return Pal::Gold; case 'A': return Pal::Green; case 'B': return Pal::Cyan; case 'C': return Pal::Orange; default: return Pal::Red; } }


static const char* kMutName[8] = { "Nessuno", "Lento", "Giganti", "Ostacoli", "Danno x2", "Vita 1/2", "Veloce", "Caos" };
static const char* kMutTip[8] = { "Partita normale", "Il tempo scorre al 60%: tutto più lento", "Tutte le palle diventano giganti", "Pilastri nell'arena: rimbalzi imprevedibili", "Ogni colpo fa il doppio del danno", "Tutti partono con metà vita", "Tutte le palle sono 1,5 volte più veloci", "Un mutatore casuale a ogni round" };

static std::mutex g_diagMx; static std::string g_diagText; static std::atomic<bool> g_diagBusy{false};
static void StartDiag() {
    if (g_diagBusy.exchange(true)) return; { std::lock_guard<std::mutex> lk(g_diagMx); g_diagText.clear(); }
    std::thread([]() { std::string r; try { r = NativeNetDiagnose(); } catch (...) { r = "Errore interno nel test."; } { std::lock_guard<std::mutex> lk(g_diagMx); g_diagText = r; } g_diagBusy.store(false); }).detach();
}

static float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
static Color A(Color c, float a) { return Fade2(c, a); }

// ============================================================================
//  Salvataggi
// ============================================================================
void PallaGame::LoadKey() {
    std::ifstream f(keyFile); std::string l1, l2, l3; if (f.is_open()) { std::getline(f, l1); std::getline(f, l2); std::getline(f, l3); }
    geminiApiKey = SanitizeApiKey(l1);
    while (!l2.empty() && (l2.back() == '\r' || l2.back() == ' ')) l2.pop_back();
    if (!l3.empty()) aiMode = std::max(0, std::min(2, std::atoi(l3.c_str())));
    AiSetMode(aiMode); if (!l2.empty() && l2.find(' ') == std::string::npos) { AiSetModel(l2); savedModel = l2; }   // modello ricordato: la prima richiesta parte subito
}
void PallaGame::WriteKey() const { std::ofstream f(keyFile); if (f.is_open()) f << geminiApiKey << "\n" << AiGetModel() << "\n" << aiMode << "\n"; }
// Connessione e scelta del modello in anticipo, in silenzio: il primo messaggio parte senza attese.
void PallaGame::Warmup() {
    if (aiWarmed || geminiApiKey.empty()) return; aiWarmed = true; std::string k = geminiApiKey;
    std::thread([k]() { try { GeminiCheckKey(k); } catch (...) {} }).detach();
}
void PallaGame::LoadSettings() {
    std::ifstream f(settingsFile); if (!f.is_open()) return; float v = 1.0f; int fps = 60, vib = 1, kc = 1, th = 0, snd = 1, mus = 1, fp = 0, sa = 0;
    if (f >> v >> fps >> vib >> kc >> th >> snd) {
        if (!(f >> mus)) mus = 1; if (!(f >> fp)) fp = 0; if (!(f >> sa)) sa = 0;
        opt.volume = std::max(0.0f, std::min(1.0f, v)); opt.fps = (fps == 30 || fps == 120) ? fps : 60;
        opt.vibration = vib != 0; opt.killcam = kc != 0; opt.theme = std::max(0, std::min(3, th)); soundOn = snd != 0;
        opt.musicOn = mus != 0; opt.freePick = fp != 0; opt.skipAim = sa != 0;
    }
}
void PallaGame::WriteSettings() const { std::ofstream f(settingsFile); if (f.is_open()) f << opt.volume << " " << opt.fps << " " << (opt.vibration ? 1 : 0) << " " << (opt.killcam ? 1 : 0) << " " << opt.theme << " " << (soundOn ? 1 : 0) << " " << (opt.musicOn ? 1 : 0) << " " << (opt.freePick ? 1 : 0) << " " << (opt.skipAim ? 1 : 0) << "\n"; }
void PallaGame::LoadStats() {
    ballStats.clear(); std::ifstream f(statsFile); if (!f.is_open()) return; std::string id; int w = 0, l = 0;
    while (f >> id >> w >> l) ballStats[id] = { w, l };
}
void PallaGame::WriteStats() const {
    std::ofstream f(statsFile); if (!f.is_open()) return;
    for (const auto& kv : ballStats) f << kv.first << " " << kv.second.wins << " " << kv.second.losses << "\n";
}
void PallaGame::RecordRoundStat(int winner) {
    if (training || twoPlayer || activeMatch.fighters.empty()) return;
    auto add = [&](const BallDef* d) { if (!d) return; auto& st = ballStats[d->id]; if (winner == 0) st.wins++; else st.losses++; };
    add(selectedPrimary); if (selectedSecondary) add(selectedSecondary);
    WriteStats();
}
void PallaGame::ApplySettings() { SetMasterVolume(opt.volume); SetTargetFPS(opt.fps); SetArenaTheme(opt.theme); NativeSetRefreshRate((float)opt.fps); }

void PallaGame::LoadSave() { std::ifstream f(saveFile); if (!f.is_open()) return; std::string l; if (std::getline(f, l)) { std::istringstream iss(l); iss >> save.wins >> save.streak >> save.rp >> save.level >> save.xp >> save.bestWave; } if (save.level < 1) save.level = 1; }
void PallaGame::WriteSave() const { std::ofstream f(saveFile); if (!f.is_open()) return; f << save.wins << " " << save.streak << " " << save.rp << " " << save.level << " " << save.xp << " " << save.bestWave << "\n"; }
void PallaGame::SetToast(const std::string& msg) { toastMsg = msg; toastTimer = 3.0f; }

// Testo "formato AI" di una palla: serve a Gemini (palla attuale), al salvataggio e alla descrizione mostrata in elenco.
static std::string ScriptText(const BallDef& d) {
    char b[220]; std::string t;
    t += "CHAT: " + (d.desc.empty() ? std::string("Palla personalizzata") : d.desc) + "\n";
    t += "NAME: " + d.name + "\n";
    std::string rn = RarityName(d.rarity); for (char& c : rn) c = (char)std::toupper((unsigned char)c);
    t += "RARITY: " + rn + "\n";
    std::snprintf(b, sizeof(b), "HP: %d\nDMG: %d\nSPEED: %.2f\nSIZE: %.2f\nCOLOR: %d,%d,%d\nACCENT: %d,%d,%d\nPATTERN: %d\nTRAIL: %d\nCONTACT: %d\n",
        d.hp, d.dmg, d.speedMult, d.baseRadius, (int)d.color.r, (int)d.color.g, (int)d.color.b,
        (int)d.accentColor.r, (int)d.accentColor.g, (int)d.accentColor.b, d.pattern, d.trailStyle, d.contactMode);
    t += b; t += "STYLE: " + d.visualStyle + "\n";
    if (std::fabs(d.power - 1.0f) > 0.005f) { std::snprintf(b, sizeof(b), "POWER: %.2f\n", d.power); t += b; }
    if (d.regen > 0) { std::snprintf(b, sizeof(b), "REGEN: %.0f\n", d.regen); t += b; }
    if (d.shield > 0) t += "SHIELD: " + std::to_string(d.shield) + "\n";
    if (d.reflect > 0) t += "REFLECT: " + std::to_string(d.reflect) + "\n";
    if (d.lifesteal > 0) { std::snprintf(b, sizeof(b), "LIFESTEAL: %.0f\n", d.lifesteal); t += b; }
    t += RulesToText(d.scriptRules);
    return t;
}

static void WriteBallBlock(std::ostream& f, const BallDef& b) {
    f << b.id << " " << (int)b.rarity << " " << (int)b.color.r << " " << (int)b.color.g << " " << (int)b.color.b
      << " " << b.hp << " " << b.dmg << " " << b.speedMult << " " << b.baseRadius << " " << (b.visualStyle.empty() ? "none" : b.visualStyle) << " " << b.scriptRules.size() << " " << (b.abilityId.empty() ? "-" : b.abilityId) << " " << b.regen << " " << b.shield << " " << b.reflect << " " << b.lifesteal << " " << b.power
      << " " << (int)b.accentColor.r << " " << (int)b.accentColor.g << " " << (int)b.accentColor.b << " " << b.pattern << " " << b.trailStyle << " " << b.contactMode << "\n";
    std::string nm = b.name; for (char& c : nm) if (c == '\n' || c == '\r') c = ' ';
    std::string enc; { std::istringstream is(b.customPrompt); std::string l; while (std::getline(is, l)) { while (!l.empty() && l.back() == '\r') l.pop_back(); enc += l + "\x01"; } }
    f << nm << "\n" << enc << "\n" << SerializeScriptRules(b.scriptRules);
}
static bool ReadBallBlock(std::istream& f, BallDef& b) {
    int rar = 5, r = 34, g = 211, bl = 238, rc = 0; std::string hdr; if (!std::getline(f, hdr)) return false;
    std::istringstream iss(hdr); iss >> b.id >> rar >> r >> g >> bl >> b.hp >> b.dmg >> b.speedMult >> b.baseRadius >> b.visualStyle >> rc;
    std::string ab; if (iss >> ab && ab != "-") b.abilityId = ab;   // vecchi file: nessuna abilita'
    { float rg = 0, ls = 0, pw = 1.0f; int sh = 0, rf = 0;
      if (iss >> rg >> sh >> rf >> ls) {
          b.regen = rg; b.shield = sh; b.reflect = rf; b.lifesteal = ls;
          if (iss >> pw) {
              b.power = std::max(0.2f, std::min(5.0f, pw));
              int ar=255,ag=255,ab2=255,pt=0,tr=0,cm=0;
              if (iss >> ar >> ag >> ab2 >> pt >> tr >> cm) {
                  b.accentColor = {(unsigned char)ar,(unsigned char)ag,(unsigned char)ab2,255};
                  b.pattern = std::max(0,std::min(4,pt)); b.trailStyle = std::max(0,std::min(5,tr)); b.contactMode = std::max(0,std::min(2,cm));
              }
          }
      }
    }
    if (b.id.empty()) return false;
    b.hp = std::max(50, std::min(2000, b.hp)); b.rarity = (Rarity)std::max(0, std::min(5, rar)); b.color = { (unsigned char)r, (unsigned char)g, (unsigned char)bl, 255 };
    std::getline(f, b.name); std::getline(f, b.customPrompt); for (char& c : b.customPrompt) if (c == '\x01') c = '\n';
    std::string block; for (int k = 0; k < rc; k++) { std::string rl; if (!std::getline(f, rl)) break; block += rl + "\n"; }
    b.scriptRules = DeserializeScriptRules(block);
    ParsedBallScript ps = ParseAIScript(b.customPrompt); if (!ps.chatMsg.empty()) b.desc = ps.chatMsg;
    return true;
}

void PallaGame::LoadCustomBalls() {
    std::ifstream f(customFile); if (!f.is_open()) return; int count = 0; if (!(f >> count)) return;
    std::string dummy; std::getline(f, dummy);
    for (int i = 0; i < count; i++) {
        BallDef b; b.isCustom = true; if (!ReadBallBlock(f, b)) break;
        if (b.desc.empty()) b.desc = "Palla creata con l'AI (" + std::to_string(b.scriptRules.size()) + " regole)";
        GetBallCatalog().push_back(b);
    }
}
void PallaGame::WriteCustomBalls() const {
    std::ofstream f(customFile); if (!f.is_open()) return;
    std::vector<const BallDef*> cs; for (const auto& b : GetBallCatalog()) if (b.isCustom && !b.deleted) cs.push_back(&b);
    f << cs.size() << "\n"; for (const auto* b : cs) WriteBallBlock(f, *b);
}
// Modifiche alle palle del gioco (nome, aspetto, statistiche, regole extra): file a parte, l'abilita' integrata resta quella originale.
void PallaGame::LoadEdits() {
    std::ifstream f(editsFile); if (!f.is_open()) return; int count = 0; if (!(f >> count)) return;
    std::string dummy; std::getline(f, dummy);
    for (int i = 0; i < count; i++) {
        BallDef e; if (!ReadBallBlock(f, e)) break;
        for (auto& b : GetBallCatalog()) if (!b.isCustom && b.id == e.id) {
            b.name = e.name; b.rarity = e.rarity; b.color = e.color; b.accentColor = e.accentColor; b.pattern = e.pattern; b.trailStyle = e.trailStyle; b.contactMode = e.contactMode;
            b.hp = e.hp; b.dmg = e.dmg; b.speedMult = e.speedMult; b.baseRadius = e.baseRadius;
            b.visualStyle = e.visualStyle; b.scriptRules = e.scriptRules; b.regen = e.regen; b.shield = e.shield; b.reflect = e.reflect; b.lifesteal = e.lifesteal; b.power = e.power; if (!e.desc.empty()) b.desc = e.desc; editedIds.insert(b.id);
        }
    }
}
void PallaGame::WriteEdits() const {
    std::ofstream f(editsFile); if (!f.is_open()) return; f << editedIds.size() << "\n";
    for (const auto& id : editedIds) for (const auto& b : GetBallCatalog()) if (b.id == id) {
        BallDef c = b; c.customPrompt = ScriptText(b); WriteBallBlock(f, c);
    }
}

// ============================================================================
//  Init / sprite
// ============================================================================
void PallaGame::Init(const std::string& dataDir) {
    LocalLlmSetDataDir(dataDir);
    saveFile = dataDir + "palla_vs_palla_save.txt"; customFile = dataDir + "palla_vs_palla_custom.txt"; keyFile = dataDir + "palla_gemini_key.txt"; editsFile = dataDir + "palla_vs_palla_edits.txt"; settingsFile = dataDir + "palla_vs_palla_settings.txt"; statsFile = dataDir + "palla_vs_palla_stats.txt"; statsFile = dataDir + "palla_vs_palla_stats.txt";
    audio = Audio_Init(); ui.Init(); GfxInit();
    previewTex = LoadRenderTexture(640, 480); SetTextureFilter(previewTex.texture, TEXTURE_FILTER_BILINEAR);
    trainDummy.id = "__dummy"; trainDummy.name = "Sacco 1000 HP"; trainDummy.isDummy = true; trainDummy.frozen = true; trainDummy.hp = 1000; trainDummy.dmg = 0; trainDummy.speedMult = 0.0f;
    trainDummy.baseRadius = 1.4f; trainDummy.color = { 148, 163, 184, 255 }; trainDummy.rarity = Rarity::Raro; trainDummy.visualStyle = "none"; trainDummy.desc = "Bersaglio fermo per provare le palle.";
    { ParsedBallScript ps = ParseAIScript("NAME: Titano\nHP: 900\nDMG: 16\nSPEED: 0.8\nSIZE: 1.9\nRARITY: ULTRA\nCOLOR: 190,40,70\nSTYLE: none\nSHIELD: 150\nREGEN: 2\n"
          "RULE: trig=EVERY act=SHOCKWAVE int=\"6\" rad=\"4\" amt=\"16\"\nRULE: trig=EVERY act=PROJ int=\"2.4\" cnt=\"9\" ang=\"angle\" spd=\"9\" amt=\"7\" rad=\"0.3\"\n"
          "RULE: trig=EVERY act=PROJ int=\"3.6\" cnt=\"9\" ang=\"angle+1.5\" spd=\"8\" amt=\"7\" rad=\"0.3\"\nRULE: trig=EVERY act=SPAWN_MINION int=\"14\" cnt=\"2\" amt=\"35\"\n"
          "RULE: trig=WHEN act=ADD_STAT cond=\"hppct<50\" str=\"speed\" amt=\"0.25\" once=\"1\"\nRULE: trig=WHEN act=BLACK_HOLE cond=\"hppct<30\" x=\"ex\" y=\"ey\" dur=\"4\" rad=\"3\" amt=\"5\" spd=\"14\" once=\"1\"\n");
      bossDef.id = "__boss"; bossDef.name = "Titano"; bossDef.hp = ps.hp; bossDef.dmg = ps.dmg; bossDef.speedMult = ps.speed; bossDef.baseRadius = ps.size; bossDef.rarity = ps.rarity; bossDef.color = ps.color;
      bossDef.visualStyle = ps.style; bossDef.shield = ps.shield; bossDef.regen = ps.regen; bossDef.scriptRules = ps.rules; bossDef.desc = "Il boss: onde d'urto, raffiche e cloni. Battilo prima di perdere i tuoi 3 cuori."; }
    for (const auto& b : GetBallCatalog()) originals[b.id] = b;     // copia di fabbrica (per "Ripristina originale")
    LoadKey(); LoadCustomBalls(); LoadEdits(); LoadSave(); LoadStats(); LoadSettings(); ApplySettings(); modalKey = geminiApiKey; Warmup();
    const auto& db = GetBallCatalog();
    demoMatch.Init({ { &db[0], nullptr } }, { { &db[1], nullptr } }, true, false, 0.4f, 0, 0, 1.0f, 0.0f);
    for (const auto& b : db) BuildSprite(&b);
}
void PallaGame::Shutdown() {
    StopRate(); AiCancel(); if (aiThread.joinable()) aiThread.join(); LocalLlmShutdown();
    for (auto& kv : sprites) UnloadRenderTexture(kv.second);
    sprites.clear(); if (previewTex.id > 0) UnloadRenderTexture(previewTex);
    ui.Unload(); Audio_Unload(&audio);
}
void PallaGame::BuildSprite(const BallDef* def, bool force) {
    if (!def) return;
    auto it = sprites.find(def->id);
    if (it != sprites.end()) { if (!force) return; UnloadRenderTexture(it->second); sprites.erase(it); }
    RenderTexture2D rt = LoadRenderTexture(256, 256); SetTextureFilter(rt.texture, TEXTURE_FILTER_BILINEAR);
    RenderBallSprite(def, rt, 0.9f, false); sprites[def->id] = rt;
}
const RenderTexture2D* PallaGame::GetSprite(const BallDef* def) const { auto it = sprites.find(def->id); return it == sprites.end() ? nullptr : &it->second; }
Camera3D PallaGame::ArenaCam(float shake) const { return MakeArenaCamera(shake); }

// ============================================================================
//  Flusso partita
// ============================================================================
void PallaGame::Go(GameState s) { state = s; killCam = 0; killCamPlayed = false; SND(SFX_CLICK); }
void PallaGame::RollDraftThree() {
    std::vector<const BallDef*> all; for (const auto& b : GetBallCatalog()) if (!b.deleted) all.push_back(&b);
    for (size_t i = all.size(); i > 1; i--) std::swap(all[i - 1], all[rand() % i]);
    draftChoices.assign(all.begin(), all.begin() + std::min<size_t>(3, all.size()));
}
void PallaGame::StartNewMatch() {
    allyHearts = 3; enemyHearts = (mode == GameMode::MODE_BOSS || mode == GameMode::MODE_BRAWL) ? 1 : 3;
    roundNum = 1; survWave = 1; survCarry = 0; pickingP2 = false; if (mode != GameMode::MODE_1V1 && mode != GameMode::MODE_BRAWL) twoPlayer = false;
    upgHp = 0; upgDmg = 0; upgSpd = 1.0f; upgRegen = 0.0f; PrepareNextRound();
}
void PallaGame::StartTwoPlayer() { btActive = false; mode = GameMode::MODE_1V1; twoPlayer = true; StartNewMatch(); }

void PallaGame::PrepareNextRound() {
    selectedPrimary = nullptr; selectedSecondary = nullptr; p2Ball = nullptr; pickingSecondFusion = false; rpsPlayer = -1; rpsEnemy = -1; rpsOutcome = 0; rpsShowTimer = 0; pickingP2 = false; aimPlayer = 1;
    btHostReady = false; btClientReady = false; btClientBallId.clear();
    const auto& db = GetBallCatalog(); auto pickE = [&]() -> const BallDef* { size_t i = rand() % db.size(); while (db[i].deleted) i = (i + 1) % db.size(); return &db[i]; };
    roundEnemies.clear();
    if (mode == GameMode::MODE_2V2) { roundEnemies.push_back({ pickE(), nullptr }); roundEnemies.push_back({ pickE(), nullptr }); roundAlly = pickE(); }
    else if (mode == GameMode::MODE_FUSION) { roundEnemies.push_back({ pickE(), pickE() }); roundAlly = nullptr; }
    else { roundEnemies.push_back({ pickE(), nullptr }); roundAlly = nullptr; }
    if (mode == GameMode::MODE_BOSS) { roundEnemies.clear(); roundEnemies.push_back({ &bossDef, nullptr }); roundAlly = nullptr; }
    if (mode == GameMode::MODE_SURVIVAL) { MakeWaveEnemies(); roundAlly = nullptr; }
    roundMut = (mutator == 7) ? 1 + rand() % 6 : mutator;
    draftWaitTimer = 0.0f;
    RollDraftThree();
    if (btActive && btIsHost) {
        std::string m = "ROUND:" + std::to_string((int)mode) + ":" + std::to_string(roundMut) + ":" + (roundEnemies.empty() ? "blade" : roundEnemies[0].first->id);
        NativeBtSend(m);
    }
    state = (mode == GameMode::MODE_RPS && !btActive) ? GameState::RPS : GameState::DRAFT; SND(SFX_CLICK);
}

// ---------------- mutatori e modalita' speciali ----------------
void PallaGame::ApplyMutator(ArenaMatch& m, int mut) {
    switch (mut) {
        case 1: m.timeMul = 0.6f; break;
        case 2: for (auto& f : m.fighters) f.r *= 1.45f; break;
        case 3: { static const float px[5] = { -3.3f, 3.3f, -3.3f, 3.3f, 0.0f }, py[5] = { -3.0f, -3.0f, 3.0f, 3.0f, 0.0f };
                  for (int i = 0; i < 5; i++) { float sz = (i == 4) ? 1.8f : 1.4f; m.tempWalls.push_back({ -1, { px[i] - sz * 0.5f, py[i] - sz * 0.5f, sz, sz }, 1e9f, true, { 96, 116, 170, 255 } }); } break; }
        case 4: m.dmgMul = 2.0f; break;
        case 5: for (auto& f : m.fighters) { f.maxHp = std::max(1, f.maxHp / 2); f.hp = std::min(f.hp, f.maxHp); } break;
        case 6: for (auto& f : m.fighters) { f.speedMult *= 1.5f; f.vel.x *= 1.5f; f.vel.y *= 1.5f; } break;
        default: break;
    }
}

void PallaGame::SetupMatchExtras(ArenaMatch& m, bool launching) {
    ApplyMutator(m, roundMut);
    if (mode == GameMode::MODE_BRAWL && !m.fighters.empty()) {
        m.fighters[0].brawler = true;
        if (btActive && m.fighters.size() > 1) m.fighters[1].brawler = true;
    }
    if (mode == GameMode::MODE_SURVIVAL) {
        float hpMul = 1.0f + 0.15f * (float)(survWave - 1); int bonus = (survWave - 1) / 2;
        for (auto& f : m.fighters) if (f.team == 1) { f.maxHp = (int)((float)f.maxHp * hpMul); f.hp = f.maxHp; f.bonusDmg += bonus; }
        if (survCarry > 0 && !m.fighters.empty()) m.fighters[0].hp = std::max(1, std::min(m.fighters[0].maxHp, survCarry));
    }
    if ((twoPlayer || btActive) && m.fighters.size() > 1) {
        Fighter& f = m.fighters[1]; float sp = std::max(8.0f, std::hypot(f.vel.x, f.vel.y)); f.look = aimAngle2;
        if (launching && !f.brawler) f.vel = { cosf(aimAngle2) * sp, sinf(aimAngle2) * sp };
    }
}

void PallaGame::MakeWaveEnemies() {
    const auto& db = GetBallCatalog(); int cnt = std::min(3, 1 + (survWave - 1) / 3); roundEnemies.clear();
    for (int i = 0; i < cnt; i++) { size_t k = rand() % db.size(); while (db[k].deleted) k = (k + 1) % db.size(); roundEnemies.push_back({ &db[k], nullptr }); }
}

void PallaGame::StartSurvivalWave() {
    MakeWaveEnemies(); roundMut = (mutator == 7) ? 1 + rand() % 6 : mutator; BeginAimPhase(); LaunchRound();
}

void PallaGame::BeginAimPhase() {
    aimAngle = 0.0f; aimAngle2 = 3.14159f; aimPlayer = 1; aimTimer = 4.0f;
    if ((twoPlayer || btActive) && p2Ball) { roundEnemies.clear(); roundEnemies.push_back({ p2Ball, nullptr }); }
    std::vector<std::pair<const BallDef*, const BallDef*>> allies = { { selectedPrimary, selectedSecondary } };
    if (roundAlly) allies.push_back({ roundAlly, nullptr });
    activeMatch.Init(allies, roundEnemies, false, mode == GameMode::MODE_RANKED, aimAngle, upgHp + (rpsOutcome == 1 ? 25 : 0), upgDmg + (rpsOutcome == 1 ? 2 : 0), upgSpd, upgRegen);
    SetupMatchExtras(activeMatch, false);
    if (opt.skipAim || mode == GameMode::MODE_BRAWL) { LaunchRound(); return; }
    state = GameState::AIM;
}
void PallaGame::LaunchRound() {
    if ((twoPlayer || btActive) && p2Ball) { roundEnemies.clear(); roundEnemies.push_back({ p2Ball, nullptr }); }
    std::vector<std::pair<const BallDef*, const BallDef*>> allies = { { selectedPrimary, selectedSecondary } };
    if (roundAlly) allies.push_back({ roundAlly, nullptr });
    activeMatch.Init(allies, roundEnemies, false, mode == GameMode::MODE_RANKED, aimAngle, upgHp + (rpsOutcome == 1 ? 25 : 0), upgDmg + (rpsOutcome == 1 ? 2 : 0), upgSpd, upgRegen);
    SetupMatchExtras(activeMatch, true);
    if (btActive && btIsHost) NativeBtSend("LAUNCH");
    killCam = 0; killCamPlayed = false; state = GameState::ARENA;
}
void PallaGame::OnRoundEnded() {
    if (training) { OnTrainRoundEnded(); return; }
    lastRoundWinner = activeMatch.winnerTeam;
    RecordRoundStat(lastRoundWinner);
    RecordRoundStat(lastRoundWinner);
    if (mode == GameMode::MODE_SURVIVAL) {   // sopravvivenza: una sola vita, ondate infinite
        if (lastRoundWinner == 0) {
            int hp = activeMatch.fighters.empty() ? 1 : std::max(1, activeMatch.fighters[0].hp), mx = activeMatch.fighters.empty() ? 1 : activeMatch.fighters[0].maxHp;
            survCarry = std::min(mx, hp + (int)((float)mx * 0.25f)); survWave++; save.bestWave = std::max(save.bestWave, survWave - 1); WriteSave();
            roundBannerTimer = 0.55f; state = GameState::ROUND_END; SND(SFX_WIN);
        } else FinishMatch(false);
        return;
    }
    if (lastRoundWinner == 0) enemyHearts--; else allyHearts--;
    if (allyHearts <= 0 || enemyHearts <= 0) FinishMatch(enemyHearts <= 0);
    else { roundNum++; roundBannerTimer = 0.55f; state = GameState::ROUND_END; SND(lastRoundWinner == 0 ? SFX_WIN : SFX_KO); }
}
void PallaGame::FinishMatch(bool won) {
    if (twoPlayer) { resultInfo = { won, 0, 0, false, activeMatch.time }; SND(SFX_WIN); if (opt.vibration) NativeVibrate(90); state = GameState::RESULT; return; }   // sfida tra amici: niente XP
    int xp = won ? 100 : 50, rpD = 0;
    if (mode == GameMode::MODE_BOSS) xp = won ? 250 : 60;
    if (mode == GameMode::MODE_SURVIVAL) { xp = 30 + 20 * std::max(0, survWave - 1); won = false; }
    if (won) { save.wins++; save.streak++; if (mode == GameMode::MODE_RANKED) rpD = 30; SND(SFX_WIN); }
    else { save.streak = 0; if (mode == GameMode::MODE_RANKED) rpD = -15; SND(SFX_KO); }
    if (opt.vibration) NativeVibrate(won ? 90 : 160);
    save.rp = std::max(0, save.rp + rpD); save.xp += xp; bool lvlUp = false;
    while (save.xp >= save.level * 100) { save.xp -= save.level * 100; save.level++; lvlUp = true; }
    WriteSave(); resultInfo = { won, xp, rpD, lvlUp, activeMatch.time }; state = GameState::RESULT;
}

// ============================================================================
//  Studio AI: thread, risposte, salvataggio palla
// ============================================================================
void PallaGame::OpenAiChatStudio() {
    if (!aiEditMode && (AiBusyHere() || aiUnseen)) { aiUnseen = false; state = GameState::AI_CHAT; SND(SFX_CLICK); return; }
    draftCustom = BallDef{}; draftCustom.name = "Nuova Palla"; draftCustom.rarity = Rarity::Epico; draftCustom.color = { 34, 211, 238, 255 };
    draftCustom.hp = 100; draftCustom.dmg = 8; draftCustom.speedMult = 1.0f; draftCustom.baseRadius = 1.15f; draftCustom.visualStyle = "none"; draftCustom.isCustom = true;
    chatHistory.clear();
    ChatTurn g; g.isUser = false; g.text = "Ciao! Descrivimi la palla che vuoi: buchi neri, stop del tempo, laser rimbalzanti, ruba-abilità... Usa Gemini oppure passa a 'Modo: Locale' per generare offline in 0 ms!";
    chatHistory.push_back(g); chatInput.clear(); chatStick = true; nativeTarget = 0; aiEditMode = false; aiJobId++; aiRetried = false; liveActive = false; if (aiBusy.load()) AiCancel(); Warmup();
    state = GameState::AI_CHAT; SND(SFX_CLICK);
    if (geminiApiKey.empty() && aiMode < 2) { keyModal = true; modalKey.clear(); modalError.clear(); modalOffer = false; }
}

void PallaGame::StartAiJob(AiJob kind, const std::string& hiddenTurn) {
    if (aiBusy.load()) return;
    if (aiThread.joinable()) aiThread.join();
    aiBusy.store(true); aiBusyTime = 0.0f; liveActive = false; liveChat.clear(); liveSeen.clear(); liveDraft = draftCustom; liveTimer = 0.0f;
    unsigned sid = aiJobId; aiRunSid.store(sid); aiRunKind.store((int)kind);
    AiBeginRequest();   // STOP e testo parziale azzerati qui, non nel thread
    std::string key = (kind == AiJob::VERIFY) ? modalKey : geminiApiKey, cur = draftCustom.customPrompt;
    if (aiEditMode && editBuiltin && kind == AiJob::CHAT) cur += "\nNOTA: questa e' una palla del gioco con un'abilita integrata che NON puoi cambiare ne rimuovere. Puoi modificare statistiche e aspetto e AGGIUNGERE regole extra; se l'utente non chiede abilita nuove, non scrivere righe RULE.\n";
    std::vector<ChatTurn> hist = chatHistory;
    if (!hiddenTurn.empty()) { ChatTurn h; h.isUser = true; h.text = hiddenTurn; hist.push_back(h); }   // richiesta di correzione: Gemini la vede, tu no
    if (kind == AiJob::CHAT) NativeAiJobStarted();   // Android: servizio in primo piano, l'AI continua anche se esci
    aiThread = std::thread([this, kind, key, hist, cur, sid]() {
        AiResult r;
        try { r = (kind == AiJob::VERIFY) ? GeminiCheckKey(key) : GeminiGenerate(key, hist, cur); }
        catch (...) { r.ok = false; r.error = "Errore interno del client AI."; }
        if (kind == AiJob::CHAT) {   // notifica "palla pronta" se l'app e' in secondo piano (decide Java); formato sbagliato = nessuna notifica, riprova da sola
            std::string title, text;
            if (!r.cancelled) {
                if (r.ok) { ParsedBallScript ps = ParseAIScript(r.text); if (ps.ok) { title = "Palla pronta: " + (ps.name.empty() ? std::string("nuova palla") : ps.name); text = "Tocca per aprire Palla VS Palla"; } }
                else { title = "Gemini: errore"; text = r.error.substr(0, 110); }
            }
            NativeAiJobFinished(title, text);
        }
        { std::lock_guard<std::mutex> lk(aiMutex); aiResult = r; aiJobKind = kind; aiResultSid = sid; aiReplyReady = true; }
        aiBusy.store(false);
    });
}

void PallaGame::SendAiChatMessage() {
    std::string msg = chatInput; while (!msg.empty() && (msg.back() == ' ' || msg.back() == '\n')) msg.pop_back();
    if (msg.empty()) return;
    if (aiBusy.load()) { SetToast(AiBusyHere() ? "AI al lavoro: attendi o premi STOP" : "Un attimo, chiudo la richiesta precedente..."); return; }
    if (aiMode == 2) {
        ChatTurn u; u.isUser = true; u.text = msg; chatHistory.push_back(u); chatInput.clear(); chatStick = true;
        AiResult loc = LocalAiGenerate(chatHistory, draftCustom.customPrompt); HandleAiResult(loc, AiJob::CHAT);
        return;
    }
    if (aiMode == 2) {
        ChatTurn u; u.isUser = true; u.text = msg; chatHistory.push_back(u); chatInput.clear(); chatStick = true;
        AiResult loc = LocalAiGenerate(chatHistory, draftCustom.customPrompt); HandleAiResult(loc, AiJob::CHAT);
        return;
    }
    if (aiMode == 3) {
        ChatTurn u; u.isUser = true; u.text = msg; chatHistory.push_back(u); chatInput.clear(); chatStick = true; aiRetried = false;
        if (LocalLlmHasModelFile()) StartAiJob(AiJob::CHAT);
        else { AiResult loc = LocalAiGenerate(chatHistory, draftCustom.customPrompt); HandleAiResult(loc, AiJob::CHAT); }
        return;
    }
    if (geminiApiKey.empty()) { keyModal = true; modalKey.clear(); modalError.clear(); return; }
    ChatTurn u; u.isUser = true; u.text = msg; chatHistory.push_back(u); chatInput.clear(); chatStick = true; aiRetried = false;
    StartAiJob(AiJob::CHAT);
}

// Mentre Gemini scrive: ogni riga completa aggiorna l'anteprima (nome, colore, statistiche, regole...) e la frase CHAT appare "a macchina da scrivere".
static bool HasKeyLine(const std::string& text, const char* key) {
    std::istringstream is(text); std::string l; size_t kl = std::strlen(key);
    while (std::getline(is, l)) {
        size_t i = 0; while (i < l.size() && (l[i] == ' ' || l[i] == '*' || l[i] == '-' || l[i] == '#' || l[i] == '`')) i++;
        if (l.size() - i > kl && (l[i + kl] == ':' || l[i + kl] == '=' || l[i + kl] == ' ' || l[i + kl] == '*')) { bool ok = true; for (size_t k = 0; k < kl; k++) if (std::toupper((unsigned char)l[i + k]) != key[k]) { ok = false; break; } if (ok) return true; }
    }
    return false;
}
void PallaGame::ApplyLiveText(const std::string& text) {
    if (text == liveSeen) return; liveSeen = text;
    size_t end = text.rfind('\n'); std::string done = (end == std::string::npos) ? std::string() : text.substr(0, end + 1);
    // frase CHAT (anche se la riga e' ancora incompleta)
    { std::istringstream is(text); std::string l; liveChat.clear();
      while (std::getline(is, l)) { size_t i = 0; while (i < l.size() && (l[i] == ' ' || l[i] == '*' || l[i] == '-' || l[i] == '#' || l[i] == '`')) i++;
          if (l.size() >= i + 5 && std::toupper((unsigned char)l[i]) == 'C' && std::toupper((unsigned char)l[i + 1]) == 'H' && std::toupper((unsigned char)l[i + 2]) == 'A' && std::toupper((unsigned char)l[i + 3]) == 'T' && l[i + 4] == ':') { liveChat = l.substr(i + 5); while (!liveChat.empty() && liveChat[0] == ' ') liveChat.erase(0, 1); break; } } }
    if (done.empty()) return;
    ParsedBallScript ps = ParseAIScript(done); bool any = false;
    if (HasKeyLine(done, "NAME") && !ps.name.empty()) { liveDraft.name = ps.name; any = true; }
    if (HasKeyLine(done, "RARITY")) { liveDraft.rarity = ps.rarity; any = true; }
    if (HasKeyLine(done, "HP")) { liveDraft.hp = ps.hp; any = true; }
    if (HasKeyLine(done, "DMG")) { liveDraft.dmg = ps.dmg; any = true; }
    if (HasKeyLine(done, "SPEED")) { liveDraft.speedMult = ps.speed; any = true; }
    if (HasKeyLine(done, "SIZE")) { liveDraft.baseRadius = ps.size; any = true; }
    if (HasKeyLine(done, "COLOR")) { liveDraft.color = ps.color; any = true; }
    if (HasKeyLine(done, "STYLE")) { liveDraft.visualStyle = ps.style; any = true; }
    if (HasKeyLine(done, "REGEN")) liveDraft.regen = ps.regen;
    if (HasKeyLine(done, "SHIELD")) liveDraft.shield = ps.shield;
    if (HasKeyLine(done, "REFLECT")) liveDraft.reflect = ps.reflect;
    if (HasKeyLine(done, "LIFESTEAL")) liveDraft.lifesteal = ps.lifesteal;
    if (!ps.rules.empty()) { liveDraft.scriptRules = ps.rules; any = true; }
    if (any) liveActive = true;
}

void PallaGame::HandleAiResult(const AiResult& r, AiJob kind) {
    if (AiGetModel() != savedModel && !AiGetModel().empty()) { savedModel = AiGetModel(); WriteKey(); }
    if (kind == AiJob::VERIFY) {
        if (r.ok) { geminiApiKey = SanitizeApiKey(modalKey); WriteKey(); keyModal = false; modalError.clear(); aiWarmed = true; SetToast("API Key valida! Modello: " + r.model); SND(SFX_WIN); }
        else { modalError = r.error; modalOffer = !r.keyProblem; SND(SFX_KO); }
        return;
    }
    liveActive = false;
    if (r.cancelled) { SetToast("Richiesta annullata"); return; }
    if (!r.ok) {
        ChatTurn e; e.isUser = false; e.isError = true; e.text = r.error; chatHistory.push_back(e); chatStick = true; SND(SFX_KO);
        if (state != GameState::AI_CHAT) { aiUnseen = true; SetToast("Gemini: " + r.error.substr(0, 90)); }
        if (r.keyProblem) { keyModal = true; modalKey = geminiApiKey; modalError = r.error; modalOffer = false; }
        return;
    }
    ParsedBallScript ps = ParseAIScript(r.text);
    if (!ps.ok) {
        if (!aiRetried) {   // primo formato sbagliato: riprova da solo, senza disturbarti
            aiRetried = true; SetToast("Risposta non valida, riprovo...");
            StartAiJob(AiJob::CHAT, "Il formato della risposta non era corretto. Riscrivi la palla SOLO con le righe CHAT, NAME, RARITY, HP, DMG, SPEED, SIZE, COLOR, STYLE e RULE come negli esempi, senza altro testo."); return;
        }
        ChatTurn e; e.isUser = false; e.isError = true; e.text = "Gemini ha risposto in un formato che non riesco a leggere. Riprova descrivendo la palla con altre parole.";
        chatHistory.push_back(e); chatStick = true; SND(SFX_KO); return;
    }
    aiRetried = false;
    if (!ps.name.empty()) draftCustom.name = ps.name;
    draftCustom.rarity = ps.rarity; draftCustom.hp = ps.hp; draftCustom.dmg = ps.dmg; draftCustom.speedMult = ps.speed; draftCustom.baseRadius = ps.size;
    draftCustom.color = ps.color; draftCustom.visualStyle = ps.style; draftCustom.scriptRules = ps.rules; draftCustom.isCustom = true; draftCustom.customPrompt = r.text;
    draftCustom.regen = ps.regen; draftCustom.shield = ps.shield; draftCustom.reflect = ps.reflect; draftCustom.lifesteal = ps.lifesteal;
    draftCustom.accentColor = ps.accentColor; draftCustom.pattern = ps.pattern; draftCustom.trailStyle = ps.trailStyle; draftCustom.contactMode = ps.contactMode;
    std::string say = ps.chatMsg.empty() ? ("Creata '" + draftCustom.name + "' con " + std::to_string(ps.rules.size()) + " regole!") : ps.chatMsg;
    draftCustom.desc = say;
    if (!ps.warnings.empty()) { say += "  [Attenzione: " + std::to_string(ps.warnings.size()) + " regola/e ignorata/e: " + ps.warnings[0] + ". Chiedimi di correggere.]"; }
    ChatTurn m; m.isUser = false; m.text = r.text; m.shown = say; chatHistory.push_back(m); chatStick = true; SND(SFX_WIN);
    if (state != GameState::AI_CHAT) { aiUnseen = true; SetToast("Palla pronta: " + draftCustom.name + " - riapri l'AI Studio dal pulsante +"); }
}

void PallaGame::SaveCustomBall(bool testImmediately) {
    if (draftCustom.scriptRules.empty()) return;
    if (draftCustom.name.empty()) draftCustom.name = "Palla Custom";
    BallDef b = draftCustom; b.isCustom = true;
    int n = 0; for (const auto& x : GetBallCatalog()) if (x.isCustom) n++;
    b.id = "custom_" + std::to_string(n + 1) + "_" + std::to_string((int)GetBallCatalog().size());
    if (b.desc.empty()) b.desc = "Palla creata con l'AI (" + std::to_string(b.scriptRules.size()) + " regole)";
    GetBallCatalog().push_back(b); save.customIds.push_back(b.id); WriteCustomBalls(); WriteSave();
    spriteQueue.push_back(&GetBallCatalog().back());
    if (testImmediately) {
        allyHearts = 3; enemyHearts = 3; roundNum = 1; selectedPrimary = &GetBallCatalog().back(); selectedSecondary = nullptr; roundAlly = nullptr; rpsOutcome = 0;
        std::vector<const BallDef*> builtin; for (const auto& x : GetBallCatalog()) if (!x.isCustom) builtin.push_back(&x);
        roundEnemies = { { builtin[rand() % builtin.size()], nullptr } }; mode = GameMode::MODE_1V1; BeginAimPhase();
    } else { SetToast("Palla salvata nell'elenco!"); state = GameState::COLLECTION; collScroll = 1e6f; }
    SND(SFX_WIN);
}

// Testo digitato (UTF-8) + backspace + incolla. Su Android arriva dalla tastiera nativa.
void PallaGame::AppendTyped(std::string& t, size_t maxLen, bool singleLine) {
    const InputState& in = ui.in;
    for (int i = 0; i < in.backspaces && !t.empty(); i++) { size_t k = t.size() - 1; while (k > 0 && ((unsigned char)t[k] & 0xC0) == 0x80) k--; t.erase(k); }
    auto add = [&](const std::string& s) { for (char c : s) { if ((unsigned char)c < 32 && c != '\n') { if (c == '\t') t.push_back(' '); continue; } if (c == '\n' && singleLine) { t.push_back(' '); continue; } if (t.size() < maxLen) t.push_back(c); } };
    if (!in.typed.empty()) add(in.typed);
    if (in.ctrlV) { std::string cl = ClipGet(); if (!cl.empty()) add(cl); }
    while (!t.empty()) { size_t k = t.size() - 1; while (k > 0 && ((unsigned char)t[k] & 0xC0) == 0x80) k--; unsigned char c = (unsigned char)t[k]; size_t need = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1; if (t.size() - k < need) t.erase(k); else break; }
}

// ============================================================================
//  Logica per frame
// ============================================================================
void PallaGame::HandleBack() {
    if (btOpen) { btOpen = false; return; }
    if (syntaxOpen) { syntaxOpen = false; return; }
    if (codeOpen) { codeOpen = false; return; }
    if (diagOpen) { diagOpen = false; return; }
    if (ruleEdit) { ruleEdit = false; return; }
    if (keyModal) { keyModal = false; return; }
    if (training && (state == GameState::ARENA || state == GameState::ROUND_END || state == GameState::RESULT)) { ExitTraining(); return; }
    switch (state) {
        case GameState::AI_CHAT: if (aiEditMode) { state = GameState::EDIT; } else Go(GameState::COLLECTION); break;
        case GameState::EDIT: Go(GameState::COLLECTION); break;
        case GameState::COLLECTION: case GameState::DRAFT: case GameState::RPS: case GameState::AIM: case GameState::ARENA: case GameState::RESULT: case GameState::TIER: case GameState::SETTINGS: Go(GameState::LOBBY); break;
        default: break;
    }
}

void PallaGame::Logic(float dt) {
    const InputState& in = ui.in;
    Audio_UpdateMusic(&audio, soundOn && opt.musicOn, opt.volume);
    if (btActive) BtHandleNet(dt);
    if (toastTimer > 0.0f) toastTimer -= dt;
    if ((state == GameState::DRAFT || state == GameState::ALL_PICK) && draftWaitTimer > 0.0f) draftWaitTimer = std::max(0.0f, draftWaitTimer - dt);
    if (delConfirm > 0.0f) delConfirm -= dt;
    if (rateFinished.exchange(false)) {   // un calcolo di potenza e' terminato
        if (rateThread.joinable()) rateThread.join();
        std::lock_guard<std::mutex> lk(rateMx);
        if (rateOk.load()) {
            if (rateKind.load() == 1) { rateHave = !rateResults.empty(); if (rateHave) SetToast("Classifica pronta!"); }
            else if (!rateResults.empty()) { editWinrate = rateResults[0].winrate; editRated = true; }
        }
    }
    if (rateRunning.load() && state != GameState::TIER && state != GameState::EDIT) rateCancel.store(true);   // niente calcoli pesanti durante le partite
    if (aiBusy.load()) aiBusyTime += dt;
    AiResult r; AiJob k = AiJob::NONE; bool got = false; unsigned sid = 0;
    { std::lock_guard<std::mutex> lk(aiMutex); if (aiReplyReady) { aiReplyReady = false; r = aiResult; k = aiJobKind; sid = aiResultSid; got = true; } }
    if (got && (k == AiJob::VERIFY || sid == aiJobId)) HandleAiResult(r, k);   // risposte di una sessione chiusa vengono scartate
    if (aiBusy.load() && AiBusyHere() && aiRunKind.load() != (int)AiJob::VERIFY && !keyModal) { liveTimer -= dt; if (liveTimer <= 0.0f) { liveTimer = 0.07f; ApplyLiveText(AiStreamPartial()); } }

    if (in.nativeTextReady) {
        if (nativeTarget == 1) { chatInput = in.nativeText; SendAiChatMessage(); }
        else if (nativeTarget == 2) { modalKey = in.nativeText; modalError.clear(); }
        else if (nativeTarget == 3) { editDraft.name = in.nativeText.substr(0, 40); }
        else if (nativeTarget == 4) { editDraft.desc = in.nativeText.substr(0, 200); }
        else if (nativeTarget == 5) {
            codeBuf = in.nativeText;
            ParsedBallScript ps = ParseAIScript(codeBuf);
            if (!ps.rules.empty() || codeBuf.find_first_not_of(" \n\r\t") == std::string::npos) { editDraft.scriptRules = ps.rules; codeErr.clear(); SetToast(ps.warnings.empty() ? "Regole aggiornate" : "Regole aggiornate (" + std::to_string(ps.warnings.size()) + " ignorate)"); }
            else codeErr = "Nessuna regola valida nel testo";
        }
        else if (nativeTarget == 7) {
            collSearch = in.nativeText.substr(0, 40); collScroll = 0;
        }
        else if (nativeTarget == 6) {
            std::string val = in.nativeText;
            if (ruleTextTarget == 1) ruleDraft.cond = val;
            else if (ruleTextTarget == 2) ruleDraft.amt = val;
            else if (ruleTextTarget == 3) ruleDraft.interval = val;
            else if (ruleTextTarget == 4) ruleDraft.strArg = val;
            else if (ruleTextTarget == 5) ruleDraft.ang = val;
            ruleTextTarget = 0;
        }
        nativeTarget = 0;
    }
    if (keyModal) { AppendTyped(modalKey, 220, true); if (in.enter && !aiBusy.load() && !modalKey.empty()) { modalError.clear(); StartAiJob(AiJob::VERIFY); } }
    else if (codeOpen) { AppendTyped(codeBuf, 4000, false); }
    else if (ruleEdit && ruleTextTarget > 0) {
        std::string* tg = (ruleTextTarget==1?&ruleDraft.cond:(ruleTextTarget==2?&ruleDraft.amt:(ruleTextTarget==3?&ruleDraft.interval:(ruleTextTarget==4?&ruleDraft.strArg:&ruleDraft.ang))));
        AppendTyped(*tg, 80, true); if (in.enter) ruleTextTarget = 0;
    }
    else if ((state == GameState::COLLECTION || state == GameState::DRAFT || state == GameState::ALL_PICK) && collFocus == 1) { AppendTyped(collSearch, 40, true); if (in.enter) collFocus = 0; }
    else if (state == GameState::AI_CHAT) { AppendTyped(chatInput, 400, true); if (in.enter) SendAiChatMessage(); }
    else if (state == GameState::EDIT && editFocus != 0) {
        if (editFocus == 1) AppendTyped(editDraft.name, 22, true); else AppendTyped(editDraft.desc, 160, true);
        if (in.enter) editFocus = 0;
    }
    if (in.back) HandleBack();

    if (state == GameState::AIM) {
        aimTimer -= dt; size_t ai = (twoPlayer && aimPlayer == 2) ? 1 : 0;
        Rectangle lr = { W - 250.0f, H - 92.0f, 230.0f, 70.0f };
        if (in.down && !ui.Inside(lr, in.pressPos) && in.pressPos.y > 60.0f && activeMatch.fighters.size() > ai) {
            Vector3 bp = { activeMatch.fighters[ai].pos.x, activeMatch.fighters[ai].r, activeMatch.fighters[ai].pos.y };
            Vector2 sp = GetWorldToScreen(bp, curCam); sp.x /= ui.scale; sp.y /= ui.scale;
            float dx = in.pos.x - sp.x, dy = in.pos.y - sp.y;
            if (dx * dx + dy * dy > 16.0f) { float an = atan2f(dy, dx); if (ai == 0) aimAngle = an; else aimAngle2 = an; activeMatch.fighters[ai].look = an; }
        }
        if (aimTimer <= 0.0f) { if (twoPlayer && aimPlayer == 1) { aimPlayer = 2; aimTimer = 4.0f; } else { LaunchRound(); return; } }
    }
    if (state == GameState::ROUND_END) {
        if (in.pressed) roundBannerTimer = 0.0f;
        roundBannerTimer -= dt;
        if (roundBannerTimer <= 0.0f) {
            if (training) { StartTrainRound(); return; }
            if (mode == GameMode::MODE_SURVIVAL) { StartSurvivalWave(); return; }
            if (mode == GameMode::MODE_TOURNAMENT) { upgOptions[0] = rand() % 4; upgOptions[1] = (upgOptions[0] + 1) % 4; upgOptions[2] = (upgOptions[0] + 2) % 4; state = GameState::UPGRADE; }
            else PrepareNextRound();
        }
        return;
    }
    if (state == GameState::RPS && rpsPlayer >= 0) { rpsShowTimer -= dt; if (rpsShowTimer <= 0.0f) state = GameState::DRAFT; return; }
    if (state == GameState::LOBBY) demoMatch.Update(dt, &audio, false);
    if (state == GameState::ARENA) {
        if (mode == GameMode::MODE_BRAWL && !activeMatch.ended && !activeMatch.fighters.empty() && (!btActive || btIsHost)) {
            Vector2 mv{0, 0};
            if (IsKeyDown(KEY_W) || IsKeyDown(KEY_UP)) mv.y -= 1.0f;
            if (IsKeyDown(KEY_S) || IsKeyDown(KEY_DOWN)) mv.y += 1.0f;
            if (IsKeyDown(KEY_A) || IsKeyDown(KEY_LEFT)) mv.x -= 1.0f;
            if (IsKeyDown(KEY_D) || IsKeyDown(KEY_RIGHT)) mv.x += 1.0f;
            Rectangle atkBtn = { W - 150.0f, H - 170.0f, 126.0f, 126.0f };
            if (in.pressed && in.pressPos.x < W * 0.48f && in.pressPos.y > 70.0f) { joyCenter = in.pressPos; joyActive = true; }
            if (!in.down) joyActive = false;
            if (joyActive) {
                Vector2 d = { in.pos.x - joyCenter.x, in.pos.y - joyCenter.y };
                float l = std::hypot(d.x, d.y);
                if (l > 8.0f) mv = { d.x / std::max(45.0f, l), d.y / std::max(45.0f, l) };
            }
            bool fire = IsKeyDown(KEY_SPACE) || IsKeyDown(KEY_F) || (in.down && ui.Inside(atkBtn, in.pressPos));
            Vector3 bp = { activeMatch.fighters[0].pos.x, activeMatch.fighters[0].r, activeMatch.fighters[0].pos.y };
            Vector2 sp = GetWorldToScreen(bp, curCam); sp.x /= ui.scale; sp.y /= ui.scale;
            if (in.pos.x > 0 && !joyActive && !ui.Inside(atkBtn, in.pos) && std::hypot(in.pos.x - sp.x, in.pos.y - sp.y) > 12.0f)
                brawlAimAng = atan2f(in.pos.y - sp.y, in.pos.x - sp.x);
            else if (std::hypot(mv.x, mv.y) > 0.1f) brawlAimAng = atan2f(mv.y, mv.x);
            if (!btActive && !fire && in.pressed && in.pressPos.x >= W * 0.48f && !ui.Inside(atkBtn, in.pressPos) && in.pressPos.y > 70.0f) fire = true;
            activeMatch.BrawlControl(0, mv, brawlAimAng, fire, &audio, soundOn);
        }
        if (btActive && !btIsHost) {
            if (mode == GameMode::MODE_BRAWL && !activeMatch.fighters.empty()) {
                Vector2 mv{0,0};
                if (IsKeyDown(KEY_W)||IsKeyDown(KEY_UP)) mv.y-=1; if (IsKeyDown(KEY_S)||IsKeyDown(KEY_DOWN)) mv.y+=1;
                if (IsKeyDown(KEY_A)||IsKeyDown(KEY_LEFT)) mv.x-=1; if (IsKeyDown(KEY_D)||IsKeyDown(KEY_RIGHT)) mv.x+=1;
                Rectangle atkBtn = { W - 150.0f, H - 170.0f, 126.0f, 126.0f };
                if (in.pressed && in.pressPos.x < W * 0.48f && in.pressPos.y > 70.0f) { joyCenter = in.pressPos; joyActive = true; }
                if (!in.down) joyActive = false;
                if (joyActive) { Vector2 d = { in.pos.x - joyCenter.x, in.pos.y - joyCenter.y }; float l = std::hypot(d.x, d.y); if (l > 8.0f) mv = { d.x / std::max(45.0f, l), d.y / std::max(45.0f, l) }; }
                bool fire = IsKeyDown(KEY_SPACE) || (in.down && ui.Inside(atkBtn, in.pressPos));
                if (std::hypot(mv.x, mv.y) > 0.1f) brawlAimAng = atan2f(mv.y, mv.x);
                BtSendInput(mv, brawlAimAng, fire);
            }
        } else if (!trainSettings) for (int s = 0; s < simSpeed; s++) if (!activeMatch.ended) activeMatch.Update(dt, &audio, soundOn);
        if (btActive && btIsHost) { btSyncT += dt; if (btSyncT >= 0.05f) { btSyncT = 0; BtSendState(); } }
        if (training && !trainSettings) {   // curva dei danni: un punto ogni mezzo secondo
            auto& cv = trainCurve[std::max(0, std::min(2, trainRound - 1))];
            while (activeMatch.time >= (float)(cv.size() + 1) * 0.5f && cv.size() < 400) { float d = 0; for (const auto& f : activeMatch.fighters) if (f.team == 1 && !f.isMinion) { d = (float)std::max(0, trainOppMax - std::max(0, f.hp)); break; } cv.push_back(d); }
        }
        if (training && !trainSettings && !activeMatch.ended && activeMatch.time >= 60.0f) { activeMatch.ended = true; activeMatch.winnerTeam = -1; }   // limite di 60 s per round
        if (activeMatch.ended) {
            if (opt.killcam && !killCamPlayed && activeMatch.winnerTeam >= 0) {   // rallenty sull'ultimo colpo: zoom sulla palla sconfitta
                killCamPlayed = true; killCam = 1.5f; killPos = { 0, 0 };
                for (const auto& f : activeMatch.fighters) if (f.hp <= 0 && f.team != activeMatch.winnerTeam) { killPos = f.pos; break; }
                if (opt.vibration) NativeVibrate(70);
            }
            if (killCam > 0.0f) { killCam -= dt; activeMatch.UpdateFx(dt * 0.3f); if (killCam <= 0.0f) { killCam = 0; killCamPlayed = false; OnRoundEnded(); } }
            else { killCamPlayed = false; OnRoundEnded(); }
        }
    }
}

// ============================================================================
//  Frame: 2D (sfondo) -> 3D (arena) -> 2D (interfaccia)
// ============================================================================
void PallaGame::Frame(float dt, const InputState& in, float virtW, float uiScale) {
    W = virtW; H = (float)GetScreenHeight() / uiScale; ui.Begin(in, virtW, uiScale); ui.H = H; globalTime += dt; frameDt = dt;
    curCam = MakeArenaCamera((state == GameState::ARENA || state == GameState::ROUND_END) ? activeMatch.shake : 0.0f);
    if (killCam > 0.0f && state == GameState::ARENA) {   // zoom morbido sul punto del K.O.
        float u = 1.0f - killCam / 1.5f, e = sinf(std::min(1.0f, u * 2.0f) * 1.5708f);
        curCam.position = { killPos.x * 0.45f * e, 23.0f - 8.0f * e, killPos.y * 0.45f * e + 0.01f }; curCam.target = { killPos.x * 0.5f * e, 0.0f, killPos.y * 0.5f * e };
    }
    Logic(dt);

    // render-to-texture: sempre fuori da qualsiasi Begin/EndMode2D
    while (!spriteQueue.empty()) { BuildSprite(spriteQueue.back()); spriteQueue.pop_back(); }
    while (!spriteRefresh.empty()) { BuildSprite(spriteRefresh.back(), true); spriteRefresh.pop_back(); }
    if (state == GameState::EDIT) RenderBallSprite(&editDraft, previewTex, globalTime * 0.8f, true);
    if (state == GameState::AI_CHAT) RenderBallSprite((AiBusyHere() && liveActive) ? &liveDraft : &draftCustom, previewTex, globalTime * 0.8f, true);

    ClearBackground(Pal::Bg0);
    Camera2D c2 = { { 0, 0 }, { 0, 0 }, 0.0f, uiScale };
    BeginMode2D(c2); DrawBackdrop(ui, globalTime); EndMode2D();

    if (state == GameState::LOBBY) RenderArena3D(demoMatch, curCam, globalTime);
    else if (state == GameState::AIM && !activeMatch.fighters.empty()) {
        AimInfo ai = { activeMatch.fighters[0].pos, aimAngle, globalTime };
        RenderArena3D(activeMatch, curCam, globalTime, &ai);
    } else if (state == GameState::ARENA || state == GameState::ROUND_END) RenderArena3D(activeMatch, curCam, globalTime);

    BeginMode2D(c2);
    if (keyModal || trainSettings || diagOpen || ruleEdit || codeOpen || syntaxOpen || btOpen) ui.enabled = false;
    switch (state) {
        case GameState::LOBBY: ScreenLobby(); break;
        case GameState::COLLECTION: ScreenCollection(); break;
        case GameState::AI_CHAT: ScreenAiChat(); break;
        case GameState::RPS: ScreenRps(); break;
        case GameState::DRAFT: case GameState::ALL_PICK: ScreenDraft(); break;
        case GameState::AIM: ScreenAim(); break;
        case GameState::ARENA: case GameState::ROUND_END: ScreenArena(); break;
        case GameState::UPGRADE: ScreenUpgrade(); break;
        case GameState::RESULT: ScreenResult(); break;
        case GameState::EDIT: ScreenEdit(); break;
        case GameState::TIER: ScreenTier(); break;
        case GameState::SETTINGS: ScreenSettings(); break;
    }
    Toast();
    if (trainSettings && training && state == GameState::ARENA) TrainSettingsModal();
    if (keyModal) KeyModal();
    if (diagOpen) DiagModal();
    if (ruleEdit) RuleEditorModal();
    if (codeOpen) CodeModal();
    if (syntaxOpen) SyntaxModal();
    if (btOpen) BtModal();
    EndMode2D();
}

// ============================================================================
//  Componenti comuni
// ============================================================================
static const char* kModeName[9] = { "1 vs 1 Classico", "2 vs 2 Squadre", "Fusion Mode", "1v1 Classificata", "Torneo Upgrade", "Sasso Carta Forbice", "Sopravvivenza", "Boss: Titano", "Brawl Arena" };
static const char* kModeDesc[9] = { "Duello 3D classico. Vince chi vince 2 round su 3.", "Tu + alleato contro 2 nemici.", "Fondi 2 palle e usa entrambe le abilità.",
                                    "Classificata: +30 RP vittoria, -15 sconfitta.", "Potenziamenti permanenti dopo ogni round.", "Mini-duello RPS per +25 HP e +2 DMG.",
                                    "Ondate infinite sempre più forti.", "Affronta il Boss Titano da 900 HP!", "Muovi TU la palla come un brawler e spara!" };
static const char* kModeTag[9] = { "1v1", "2v2", "FUSE", "RANK", "UPG", "RPS", "WAVE", "BOSS", "BRAWL" };
static Color ModeAccent(int i) { const Color a[9] = { Pal::Cyan, Pal::Blue, Pal::Purple, Pal::Gold, Pal::Orange, Pal::Pink, Pal::Green, Pal::Red, { 56, 232, 180, 255 } }; return a[i % 9]; }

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
        { "HP", (float)d->hp, 100.0f, Pal::Red, "" }, { "DANNO", (float)d->dmg, 40.0f, Pal::Orange, "" }, { "VELOCITÀ", d->speedMult, 2.0f, Pal::Cyan, "" } };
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

// ============================================================================
//  ELENCO PALLE
// ============================================================================
void PallaGame::ScreenCollection() {
    DrawRectangleGradientH(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 5, 8, 18, 150 }, { 5, 8, 18, 60 });
    TopBar("", true); Rail();
    float cx = 236, cw = W - cx - 16;
    if (collPick) { ui.Text("CAMPO DI PROVA", cx, 74, 24, Pal::Green, true); ui.Text("Scegli la tua palla: affronta un sacco fermo da 1000 HP. 3 round, puoi uscire quando vuoi.", cx + 250, 82, 14, Pal::Muted); }
    else { ui.Text("ELENCO PALLE", cx, 74, 24, Pal::Text, true); char cnt[40]; int live2 = 0; for (const auto& b : GetBallCatalog()) if (!b.deleted) live2++; std::snprintf(cnt, sizeof(cnt), "%d palle sbloccate", live2); ui.Text(cnt, cx + 190, 82, 14, Pal::Muted); }
    // filtri rarità
    const char* names[7] = { "TUTTE", RarityName(Rarity::Raro), RarityName(Rarity::SuperRaro), RarityName(Rarity::Epico), RarityName(Rarity::Mitico), RarityName(Rarity::Leggendario), RarityName(Rarity::Ultra) };
    float fx = cx, fy = 106;
    for (int i = 0; i < 7; i++) {
        float w = ui.Measure(names[i], 12.5f, true).x + 22; Color c = (i == 0) ? Pal::Cyan : RarityColor((Rarity)(i - 1));
        if (ui.Chip({ fx, fy, w, 28 }, names[i], c, rarFilter == i - 1, 12.5f)) { rarFilter = i - 1; collScroll = 0; SND(SFX_CLICK); }
        fx += w + 6;
    }
    if (ui.Chip({ fx, fy, 88, 28 }, "Solo mie", Pal::Purple, collMineOnly, 12.5f)) { collMineOnly = !collMineOnly; collScroll = 0; SND(SFX_CLICK); }
    // Barra di ricerca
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
            ui.Wrap(AiBusyHere() ? "AI al lavoro... tocca per tornare alla chat." : (aiUnseen ? "Palla pronta! Tocca per vederla." : "Descrivi una palla a Gemini o usa l'AI Locale offline."), q.x + 16, q.y + 172, q.width - 32, 13, (AiBusyHere() || aiUnseen) ? Pal::Cyan : Pal::Muted, true, false, 3);
            if (ui.Click(r) && visible) { OpenAiChatStudio(); break; }
        } else if (i == 1 && !collPick) {
            bool held = ui.Held(r) && visible; Rectangle q = r; if (held) q.y += 2;
            ui.Panel(q, 16, { 16, 30, 42, 250 }, A(Pal::Green, 0.85f), 2.2f);
            DrawRectangleRounded({ q.x + 3, q.y + 3, q.width - 6, 100 }, 0.25f, 10, A(Pal::Green, 0.12f));
            float px = q.x + q.width * 0.5f, py = q.y + 74; DrawCircleV({ px, py }, 38, A(Pal::Green, 0.18f));
            DrawRectangleRounded({ px - 18, py - 18, 36, 36 }, 0.25f, 6, Pal::Green); DrawRectangleRounded({ px - 10, py - 10, 20, 20 }, 0.25f, 4, { 16, 30, 42, 255 });
            ui.TextC("CREA SENZA AI", px, q.y + 148, 19, Pal::Text, true);
            ui.Wrap("Editor manuale completo: statistiche, buchi neri, stop tempo o codice Python.", q.x + 16, q.y + 172, q.width - 32, 13, Pal::Muted, true, false, 3);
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

// ============================================================================
//  STUDIO AI
// ============================================================================
void PallaGame::ScreenAiChat() {
    aiUnseen = false;
    DrawRectangle(0, 0, (int)std::ceil(W), 58, { 8, 12, 24, 235 }); DrawRectangle(0, 57, (int)std::ceil(W), 1, { 255, 255, 255, 26 });
    if (ui.Button({ 14, 9, 118, 40 }, "Indietro", Pal::PanelHi, Pal::Text, 16)) { if (aiEditMode) state = GameState::EDIT; else Go(GameState::COLLECTION); return; }
    ui.Text("AI STUDIO", 148, 9, 26, Pal::Text, true);
    ui.Text(aiMode == 2 ? "AI Locale Istantanea (0 ms, offline)" : (aiMode == 3 ? (LocalLlmHasModelFile() ? "LLM Qwen2.5-0.5B Offline (-O3)" : "AI Locale (scarica Qwen2.5 per LLM)") : (AiGetModel().empty() ? "creatore di palle con Gemini" : ("Gemini  -  " + AiGetModel()).c_str())), 150, 36, 12.5f, aiMode >= 2 ? Pal::Green : Pal::Muted);
#ifdef _WIN32
    if (aiMode == 3 && !LocalLlmHasModelFile()) {
        if (LocalLlmDownloading()) {
            long long dg = 0, dt = 1; LocalLlmDownloadProgress(dg, dt);
            char dlb[48]; std::snprintf(dlb, sizeof(dlb), "Scarico Qwen2.5... %lld/%lld MB", dg / 1048576, dt / 1048576);
            ui.Pill({ W - 790.0f, 14, 185, 30 }, dlb, Pal::PanelHi, Pal::Cyan, 12.0f);
        } else if (ui.Chip({ W - 790.0f, 14, 185, 30 }, "Scarica Qwen2.5 (398MB)", Pal::Green, false, 12.0f)) {
            LocalLlmStartDownload();
        }
    }
#endif
    bool hasKey = !geminiApiKey.empty();
    if (ui.Button({ W - 354.0f, 9, 196, 40 }, hasKey ? "API Key: OK (cambia)" : "IMPOSTA API KEY", hasKey ? Color{ 28, 92, 62, 255 } : Pal::Orange, hasKey ? Pal::Text : Color{ 40, 20, 4, 255 }, 15)) { keyModal = true; modalKey = geminiApiKey; modalError.clear(); modalOffer = false; }
    if (ui.Button({ W - 150.0f, 9, 136, 40 }, "Ottieni key", Pal::Blue, WHITE, 15)) OpenURL("https://aistudio.google.com/apikey");
    { static const char* modeNm[4] = { "Modo: Gemini Lite", "Modo: Gemini Flash", "Modo: Locale 0ms", "Modo: Qwen 0.5B" };
      static const char* modeTip[4] = { "Gemini 3.5 Flash Lite", "Gemini 3.8 / 3.7 Flash", "Locale (0ms): crea subito senza internet!", "Qwen 0.5B (GGUF): modello neurale offline" };
      if (ui.Chip({ W - 498.0f, 14, 132, 30 }, modeNm[aiMode % 4], aiMode >= 2 ? Pal::Green : Pal::Gold, true, 12.5f)) { aiMode = (aiMode + 1) % 4; AiSetMode(aiMode); WriteKey(); SetToast(modeTip[aiMode]); }
      if (ui.Chip({ W - 596.0f, 14, 100, 30 }, "Test rete", Pal::Cyan, false, 13.0f)) { diagOpen = true; StartDiag(); } }

    float rw = 340, gap = 14; Rectangle chat = { 14, 68, W - 28 - rw - gap, H - 80 }, side = { W - 14 - rw, 68, rw, H - 80 };
    ui.Panel(chat, 18, { 12, 18, 34, 236 }, Pal::Border, 1.2f);
    // --- barra di input ---
    Rectangle inp = { chat.x + 12, chat.y + chat.height - 12 - 50, chat.width - 24 - 112, 50 }, sendR = { inp.x + inp.width + 10, inp.y, 102, 50 };
    bool busy = AiBusyHere();
    ui.Panel(inp, 14, { 22, 30, 54, 255 }, ui.Held(inp) ? Pal::Cyan : Pal::Border, 1.5f, false);
    std::string shownIn = ui.Fit(chatInput, inp.width - 28, 17);
    if (chatInput.empty()) ui.Text("Descrivi cosa deve fare la palla...", inp.x + 14, inp.y + 14, 17, Pal::Dim);
    else ui.Text(shownIn.c_str(), inp.x + 14, inp.y + 14, 17, Pal::Text);
#ifndef __ANDROID__
    if (!busy && !keyModal && ((int)(globalTime * 2.0f) & 1) == 0) { float tw = chatInput.empty() ? 0.0f : ui.Measure(shownIn.c_str(), 17).x; DrawRectangle((int)(inp.x + 15 + tw), (int)(inp.y + 12), 2, 26, Pal::Cyan); }
#endif
    if (ui.Click(inp) && !busy) { nativeTarget = 1; OpenNativeInputDialog("Cosa deve fare la palla?", chatInput); }
    if (busy) { if (ui.Button(sendR, "STOP", { 170, 40, 60, 255 }, WHITE, 18)) AiCancel(); }
    else if (ui.Button(sendR, "INVIA", Pal::Cyan, { 6, 24, 34, 255 }, 18, chatInput.empty())) SendAiChatMessage();
    // --- suggerimenti ---
    float chipsY = inp.y - 10 - 30, chipX = chat.x + 12;
    static const char* chipLabel[4] = { "Buco nero", "Ferma il tempo", "Laser rimbalzanti", "Ruba abilità" };
    static const char* chipText[4] = { "Una palla che apre un buco nero sul nemico ogni 8 secondi", "Una palla che ferma il tempo per 2 secondi quando ha poca vita",
                                       "Una palla che spara 3 laser che rimbalzano sui muri", "Una palla che ruba l'abilità del nemico e si cura" };
    for (int i = 0; i < 4; i++) {
        float w = ui.Measure(chipLabel[i], 13, true).x + 26; if (chipX + w > chat.x + chat.width - 12) break;
        if (ui.Chip({ chipX, chipsY, w, 30 }, chipLabel[i], ModeAccent(i), false, 13) && !busy) { chatInput = chipText[i]; SendAiChatMessage(); }
        chipX += w + 8;
    }
    // --- messaggi ---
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
    float y = area.y - chatScroll + (total < area.height ? 0 : 0);
    for (const auto& it : items) {
        bool user = it.t->isUser, err = it.t->isError; float bw = std::min(maxBW, ui.Measure(it.txt.c_str(), fs).x + pad * 2 + 4);
        if (it.h > pad * 2 + fs * 1.3f) bw = maxBW;   // testo a capo: bolla piena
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
        for (int i = 0; i < 3; i++) { float ph = 0.5f + 0.5f * sinf(globalTime * 6.0f - i * 0.9f); DrawCircleV({ b.x + 22 + i * 16.0f, b.y + 19 - ph * 3.0f }, 4.5f, A(Pal::Cyan, 0.4f + 0.6f * ph)); }
        char tb[48]; std::snprintf(tb, sizeof(tb), hasText ? "Gemini scrive... %ds" : "Gemini sta pensando... %ds", (int)aiBusyTime); ui.Text(tb, b.x + 66, b.y + 10, 14, Pal::Muted);
        if (hasText) ui.Wrap(liveChat, b.x + pad, b.y + 32, bw - pad * 2, fs, Pal::Text, true);
    }
    ui.ScissorEnd();

    // --- anteprima + stats ---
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
    ui.Wrap(busy ? (liveChat.empty() ? std::string("Gemini sta componendo la palla...") : liveChat) : (has ? draftCustom.desc : "Scrivi a Gemini cosa deve fare la tua palla: apparirà qui in 3D."), side.x + 18, dy + (has ? 20 : 0), side.width - 36, 13, Pal::Muted, true, false, std::max(2, (int)((btop - 8 - dy - 22) / 17.0f)));
    auto bt = [&](int i) { return Rectangle{ side.x + 14, btop + i * (bh + bg), side.width - 28, bh }; };
    if (ui.Button(bt(0), "PROVA (campo di prova)", { 26, 110, 78, 255 }, WHITE, 16, !has || busy)) { StartTraining(draftCustom, GameState::AI_CHAT); return; }
    if (aiEditMode) {
        if (ui.Button(bt(1), "APPLICA ALL'EDITOR", Pal::Blue, WHITE, 16, !has || busy)) { ApplyAiDraftToEditor(); return; }
        if (ui.Button(bt(2), "APPLICA E SALVA", Pal::Green, { 6, 30, 18, 255 }, 16, !has || busy)) { ApplyAiDraftToEditor(); SaveEdit(); return; }
    } else {
        if (ui.Button(bt(1), "SALVA NELL'ELENCO", Pal::Green, { 6, 30, 18, 255 }, 16, !has || busy)) { SaveCustomBall(false); return; }
    }
}

// ============================================================================
//  MODALE API KEY
// ============================================================================
void PallaGame::KeyModal() {
    ui.enabled = true; bool busy = aiBusy.load();
    DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 3, 5, 12, 200 });
    Rectangle r = { W * 0.5f - 285, std::max(20.0f, H * 0.5f - 205), 570, 410 }; ui.Panel(r, 22, { 16, 23, 42, 255 }, A(Pal::Cyan, 0.7f), 1.8f);
    ui.Text("Chiave API di Google AI Studio", r.x + 26, r.y + 20, 22, Pal::Text, true);
    ui.Wrap("1) Tocca \"Ottieni key\" e crea una chiave gratuita.   2) Incollala qui sotto.   3) Premi VERIFICA: controllo che funzioni e scelgo io il modello Gemini disponibile.", r.x + 26, r.y + 56, r.width - 52, 14, Pal::Muted);
    Rectangle f = { r.x + 26, r.y + 132, r.width - 52, 54 };
    ui.Panel(f, 14, { 10, 15, 30, 255 }, ui.Held(f) ? Pal::Cyan : Pal::Border, 1.5f, false);
    std::string k = modalKey, shown; if (k.empty()) shown = ""; else { shown = k.size() > 10 ? std::string(std::min<size_t>(22, k.size() - 6), '*') + k.substr(k.size() - 6) : k; }
    if (shown.empty()) ui.Text("Incolla qui la chiave (AQ.Ab... o AIza...)", f.x + 14, f.y + 17, 16, Pal::Dim); else ui.Text(ui.Fit(shown, f.width - 28, 17).c_str(), f.x + 14, f.y + 16, 17, Pal::Text);
    if (ui.Click(f)) {
#ifdef __ANDROID__
        nativeTarget = 2; OpenNativeInputDialog("Incolla la Gemini API Key", modalKey);
#endif
    }
    if (!k.empty()) { char lb[48]; std::snprintf(lb, sizeof(lb), "%d caratteri", (int)SanitizeApiKey(k).size()); ui.Text(lb, f.x + 4, f.y + 60, 12.5f, Pal::Dim); }
    float by = f.y + 84;
    if (ui.Button({ r.x + 26, by, 150, 44 }, "Incolla", Pal::PanelHi, Pal::Text, 15)) { std::string cl = ClipGet(); if (!cl.empty()) { modalKey = SanitizeApiKey(cl); modalError.clear(); } else SetToast("Appunti vuoti: copia prima la chiave"); }
    if (ui.Button({ r.x + 186, by, 150, 44 }, "Ottieni key", Pal::Blue, WHITE, 15)) OpenURL("https://aistudio.google.com/apikey");
    if (ui.Button({ r.x + 346, by, r.width - 372, 44 }, "Cancella", Pal::PanelHi, Pal::Text, 15)) { modalKey.clear(); modalError.clear(); }
    if (!modalError.empty()) ui.Wrap(modalError, r.x + 26, by + 58, r.width - 52, 14, { 255, 150, 165, 255 }, true, false, 4);
    else if (busy) { char tb[40]; std::snprintf(tb, sizeof(tb), "Verifico la chiave... %ds", (int)aiBusyTime); ui.Text(tb, r.x + 26, by + 58, 15, Pal::Cyan); }
    float fy = r.y + r.height - 24 - 52;
    if (modalOffer && !modalError.empty()) {
        if (ui.Button({ r.x + 26, fy - 56, r.width - 52, 44 }, "Salva comunque (senza verifica)", Pal::PanelHi, Pal::Orange, 15)) { geminiApiKey = SanitizeApiKey(modalKey); WriteKey(); keyModal = false; modalOffer = false; SetToast("Chiave salvata (non verificata)"); }
    }
    if (ui.Button({ r.x + 26, fy - 46, r.width - 52, 38 }, "Oppure usa AI Locale (0ms) senza API Key", Pal::PanelHi, Pal::Green, 14.5f)) { aiMode = 2; AiSetMode(2); WriteKey(); keyModal = false; SetToast("AI Locale 0ms attiva!"); }
    if (ui.Button({ r.x + 26, fy, 160, 52 }, "Chiudi", Pal::PanelHi, Pal::Text, 17)) keyModal = false;
    if (ui.Button({ r.x + 196, fy, r.width - 222, 52 }, busy ? "VERIFICA IN CORSO..." : "VERIFICA E SALVA", Pal::Green, { 6, 30, 18, 255 }, 18, busy || modalKey.empty())) { modalError.clear(); StartAiJob(AiJob::VERIFY); }
}

// ============================================================================
//  SASSO CARTA FORBICE
// ============================================================================
static void RpsIcon(int kind, float cx, float cy, float s, Color c) {
    if (kind == 0) {            // sasso
        DrawCircleV({ cx, cy + s * 0.06f }, s * 0.42f, Lighten(c, 0.55f)); DrawCircleV({ cx - s * 0.04f, cy }, s * 0.40f, c);
        DrawCircleV({ cx - s * 0.16f, cy - s * 0.14f }, s * 0.11f, { 255, 255, 255, 70 });
    } else if (kind == 1) {     // carta
        Rectangle p = { cx - s * 0.30f, cy - s * 0.40f, s * 0.60f, s * 0.80f };
        DrawRectangleRounded({ p.x, p.y + 3, p.width, p.height }, 0.14f, 8, Lighten(c, 0.55f)); DrawRectangleRounded(p, 0.14f, 8, c);
        for (int i = 0; i < 4; i++) DrawRectangle((int)(p.x + s * 0.09f), (int)(p.y + s * 0.15f + i * s * 0.14f), (int)(p.width - s * 0.18f), 3, { 40, 50, 80, 120 });
    } else {                    // forbice
        DrawLineEx({ cx - s * 0.30f, cy + s * 0.34f }, { cx + s * 0.22f, cy - s * 0.38f }, s * 0.10f, c);
        DrawLineEx({ cx + s * 0.30f, cy + s * 0.34f }, { cx - s * 0.22f, cy - s * 0.38f }, s * 0.10f, Lighten(c, 0.85f));
        DrawRing({ cx - s * 0.25f, cy + s * 0.34f }, s * 0.08f, s * 0.16f, 0, 360, 24, Lighten(c, 0.6f)); DrawRing({ cx + s * 0.25f, cy + s * 0.34f }, s * 0.08f, s * 0.16f, 0, 360, 24, Lighten(c, 0.6f));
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
        float k = Clamp01((1.5f - rpsShowTimer) * 3.0f);
        ui.Panel({ W * 0.5f - 300, 180, 600, 230 }, 24, { 16, 23, 42, 250 }, rpsOutcome == 1 ? Pal::Green : (rpsOutcome < 0 ? Pal::Red : Pal::Border), 2.5f);
        ui.TextC("TU", W * 0.5f - 160, 205, 16, Pal::Green, true); ui.TextC("NEMICO", W * 0.5f + 160, 205, 16, Pal::Red, true);
        RpsIcon(rpsPlayer, W * 0.5f - 160, 290, 120 * (0.6f + 0.4f * k), cols[rpsPlayer]); RpsIcon(rpsEnemy, W * 0.5f + 160, 290, 120 * (0.6f + 0.4f * k), cols[rpsEnemy]);
        ui.TextC("VS", W * 0.5f, 290, 30, Pal::Muted, true);
        ui.TextC(rpsOutcome == 1 ? "VINTO! +25 HP  +2 DANNO" : (rpsOutcome < 0 ? "PERSO" : "PAREGGIO"), W * 0.5f, 376, 26, rpsOutcome == 1 ? Pal::Green : (rpsOutcome < 0 ? Pal::Red : Pal::Muted), true);
    }
    if (rpsPlayer < 0 && ui.Button({ W * 0.5f - 90, y + 224, 180, 48 }, "Lobby", Pal::PanelHi, Pal::Text, 16)) Go(GameState::LOBBY);
}

// ============================================================================
//  SCELTA PALLA
// ============================================================================
void PallaGame::ScreenDraft() {
    char hdr[96];
    if (btActive) std::snprintf(hdr, sizeof(hdr), "BLUETOOTH PvP  -  SCEGLI LA TUA PALLA");
    else if (twoPlayer) std::snprintf(hdr, sizeof(hdr), "2 GIOCATORI  -  TOCCA AL GIOCATORE %d", pickingP2 ? 2 : 1);
    else if (mode == GameMode::MODE_FUSION) std::snprintf(hdr, sizeof(hdr), "ROUND %d  -  SCEGLI %s (FUSIONE)", roundNum, pickingSecondFusion ? "LA 2ª PALLA" : "LA 1ª PALLA");
    else std::snprintf(hdr, sizeof(hdr), "ROUND %d  -  SCEGLI LA TUA PALLA", roundNum);
    Hud();
    ui.TextC(hdr, W * 0.5f, 76, 24, Pal::Text, true);

    // Anteprima visiva dell'avversario (sempre visibile + 3s di attesa prima di scegliere)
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

    if (draftWaitTimer > 0.0f) {
        char wb[48]; std::snprintf(wb, sizeof(wb), "Osserva l'avversario... %.1fs", draftWaitTimer);
        ui.TextC(wb, W * 0.5f, cy + 16, 18, Pal::Gold, true);
        ui.Bar({ W * 0.5f - 180, cy + 32, 360, 10 }, 1.0f - (draftWaitTimer / 3.0f), Pal::Gold, { 36, 44, 70, 255 });
        return;
    }

    auto pickBall = [&](const BallDef* b) {
        SND(SFX_CLICK);
        if (btActive) {
            selectedPrimary = b;
            NativeBtSend(std::string("BALL:") + b->id);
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
        // Scelta libera tra tutte le palle dell'elenco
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

// ============================================================================
//  MIRA
// ============================================================================
void PallaGame::ScreenAim() {
    RenderArenaOverlay(activeMatch, curCam, ui); Hud();
    ui.Panel({ W * 0.5f - 235, 66, 470, 62 }, 18, { 10, 16, 32, 222 }, A(Pal::Cyan, 0.7f), 1.5f);
    ui.TextC("FASE DI MIRA", W * 0.5f, 86, 22, Pal::Cyan, true);
    ui.TextC("Trascina sullo schermo per puntare, poi premi LANCIA", W * 0.5f, 111, 14, Pal::Muted, false);
    float frac = Clamp01(aimTimer / 8.0f); Vector2 c = { 70, H - 64 };
    DrawCircleV(c, 40, { 10, 16, 32, 215 }); DrawRing(c, 30, 37, -90, -90 + 360 * frac, 48, aimTimer < 2.5f ? Pal::Red : Pal::Cyan);
    char tb[8]; std::snprintf(tb, sizeof(tb), "%d", (int)std::ceil(std::max(0.0f, aimTimer))); ui.TextC(tb, c.x, c.y, 28, Pal::Text, true);
    if (ui.Button({ W - 250.0f, H - 92.0f, 230, 70 }, "LANCIA!", Pal::Green, { 6, 30, 18, 255 }, 30)) { SND(SFX_CLICK); LaunchRound(); }
}

// ============================================================================
//  ARENA
// ============================================================================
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
            if (ui.Button({ W - 204.0f, H - 186.0f, 184, 48 }, simSpeed == 1 ? "Velocità x1" : "Velocità x2", simSpeed == 2 ? Pal::Orange : Pal::PanelHi, simSpeed == 2 ? Color{ 40, 20, 4, 255 } : Pal::Text, 16)) { simSpeed = (simSpeed == 1) ? 2 : 1; SND(SFX_CLICK); }
            if (ui.Button({ W - 204.0f, H - 128.0f, 184, 48 }, "Fine round", Pal::PanelHi, Pal::Cyan, 16)) { activeMatch.ended = true; activeMatch.winnerTeam = -1; OnRoundEnded(); return; }
            if (ui.Button({ W - 204.0f, H - 70.0f, 184, 48 }, "Esci dalla prova", { 120, 32, 48, 255 }, Pal::Text, 16)) { ExitTraining(); return; }
        } else {
            float k = Clamp01(roundBannerTimer * 3.0f), k2 = Clamp01((1.6f - roundBannerTimer) * 5.0f), a = std::min(k, k2);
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
        { char spB[24]; std::snprintf(spB, sizeof(spB), "Velocità x%d", simSpeed); if (ui.Button({ W - 204.0f, H - 128.0f, 184, 48 }, spB, simSpeed > 1 ? Pal::Orange : Pal::PanelHi, simSpeed > 1 ? Color{ 40, 20, 4, 255 } : Pal::Text, 16)) { simSpeed = (simSpeed == 1) ? 2 : (simSpeed == 2 ? 4 : 1); SND(SFX_CLICK); } }
        if (ui.Button({ W - 204.0f, H - 70.0f, 184, 48 }, "Abbandona", { 120, 32, 48, 255 }, Pal::Text, 16)) Go(GameState::LOBBY);
    } else {
        float k = Clamp01(roundBannerTimer * 3.0f), k2 = Clamp01((1.7f - roundBannerTimer) * 5.0f); bool won = lastRoundWinner == 0; Color c = won ? Pal::Green : Pal::Red;
        DrawRectangle(0, (int)(H * 0.5f - 62), (int)std::ceil(W), 124, { 4, 6, 14, (unsigned char)(190 * std::min(k, k2)) });
        ui.TextOut(won ? "ROUND VINTO!" : "ROUND PERSO", W * 0.5f, H * 0.5f - 8, 52, A(c, std::min(k, k2)), 2.4f);
        char sb[48]; std::snprintf(sb, sizeof(sb), "Cuori:  tu %d   -   nemico %d", allyHearts, enemyHearts); ui.TextC(sb, W * 0.5f, H * 0.5f + 34, 18, A(Pal::Text, std::min(k, k2)), false);
    }
}

// ============================================================================
//  POTENZIAMENTI (Torneo)
// ============================================================================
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
        DrawRectangleRounded({ q.x + 4, q.y + 4, q.width - 8, 90 }, 0.25f, 10, A(uc[o], 0.16f));
        DrawCircleV({ q.x + uw * 0.5f, q.y + 62 }, 34, A(uc[o], 0.25f)); DrawRing({ q.x + uw * 0.5f, q.y + 62 }, 28, 34, 0, 360, 36, uc[o]);
        DrawRectangleRounded({ q.x + uw * 0.5f - 3.0f, q.y + 46, 6, 32 }, 1.0f, 6, uc[o]); DrawRectangleRounded({ q.x + uw * 0.5f - 16.0f, q.y + 59, 32, 6 }, 1.0f, 6, uc[o]);
        ui.TextC(uN[o], q.x + uw * 0.5f, q.y + 130, 22, Pal::Text, true);
        ui.Wrap(uD[o], q.x + 22, q.y + 160, uw - 44, 14.5f, Pal::Muted, true, false, 3);
        if (ui.Click(r)) {
            if (o == 0) upgHp += 25; else if (o == 1) upgDmg += 2; else if (o == 2) upgSpd += 0.12f; else upgRegen += 3.0f;
            SND(SFX_WIN); PrepareNextRound(); return;
        }
    }
}

// ============================================================================
//  RISULTATO
// ============================================================================
void PallaGame::ScreenResult() {
    if (training) {
        DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 3, 5, 12, 175 });
        Rectangle r = { W * 0.5f - 330, std::max(10.0f, H * 0.5f - 262), 660, 524 }; ui.Panel(r, 26, { 16, 23, 42, 252 }, Pal::Green, 2.5f);
        DrawRectangleRounded({ r.x + 4, r.y + 4, r.width - 8, 92 }, 0.2f, 10, A(Pal::Green, 0.12f));
        ui.TextC("PROVA COMPLETATA", r.x + r.width * 0.5f, r.y + 36, 36, Pal::Green, true);
        ui.TextC(ui.Fit(trainBall.name, r.width - 60, 18, true).c_str(), r.x + r.width * 0.5f, r.y + 70, 18, Pal::Text, true);
        ui.TextC(ui.Fit("contro " + trainDummy.name, r.width - 60, 13.5f).c_str(), r.x + r.width * 0.5f, r.y + 92, 13.5f, Pal::Muted, false);
        float totDps = 0.0f; static const Color rc3[3] = { { 34, 211, 238, 255 }, { 245, 180, 25, 255 }, { 244, 114, 182, 255 } };
        for (int i = 0; i < 3; i++) {
            const TrainStat& st = trainStats[i]; float y = r.y + 110 + i * 46.0f, dps = (float)st.dmg / std::max(0.1f, st.time); totDps += dps;
            ui.Panel({ r.x + 26, y, r.width - 52, 40 }, 12, { 22, 30, 54, 255 }, { 60, 78, 120, 140 }, 1.0f, false);
            DrawRectangleRounded({ r.x + 34, y + 12, 6, 16 }, 1.0f, 6, rc3[i]);
            char a2[24]; std::snprintf(a2, sizeof(a2), "Round %d", i + 1); ui.Text(a2, r.x + 50, y + 10, 16, Pal::Muted, true);
            char b2[80]; if (st.killed) std::snprintf(b2, sizeof(b2), "Distrutto in %.1fs", st.time); else std::snprintf(b2, sizeof(b2), "Danno %d su %d in %.0fs", st.dmg, st.oppMax, st.time);
            ui.Text(b2, r.x + 150, y + 10, 16, st.killed ? Pal::Green : Pal::Orange, true);
            char c2[32]; std::snprintf(c2, sizeof(c2), "%.0f / s", dps); ui.TextR(c2, r.x + r.width - 42, y + 10, 16, Pal::Text, true);
        }
        char m2[64]; std::snprintf(m2, sizeof(m2), "Media: %.0f danni al secondo", totDps / 3.0f); ui.TextC(m2, r.x + r.width * 0.5f, r.y + 262, 17, Pal::Gold, true);
        // grafico dei danni nel tempo (un tratto per round)
        Rectangle gr = { r.x + 26, r.y + 284, r.width - 52, 150 }; ui.Panel(gr, 12, { 12, 18, 34, 255 }, { 50, 64, 100, 200 }, 1.2f, false);
        Rectangle pl = { gr.x + 44, gr.y + 14, gr.width - 62, gr.height - 36 }; float maxT = 5.0f; int maxD = 1;
        for (int i = 0; i < 3; i++) { maxT = std::max(maxT, trainStats[i].time); maxD = std::max(maxD, trainStats[i].oppMax); }
        for (int k = 0; k <= 4; k++) { float yy = pl.y + pl.height * (1.0f - k / 4.0f); DrawRectangle((int)pl.x, (int)yy, (int)pl.width, 1, { 255, 255, 255, 22 }); char gl[16]; std::snprintf(gl, sizeof(gl), "%d", (int)(maxD * k / 4.0f)); ui.TextR(gl, pl.x - 6, yy - 8, 11.5f, Pal::Dim); }
        for (int k = 0; k <= 4; k++) { char gl[16]; std::snprintf(gl, sizeof(gl), "%.0fs", maxT * k / 4.0f); ui.TextC(gl, pl.x + pl.width * k / 4.0f, pl.y + pl.height + 12, 11.5f, Pal::Dim, false); }
        for (int i = 0; i < 3; i++) {
            const auto& cv = trainCurve[i]; if (cv.empty()) continue; Vector2 prev = { pl.x, pl.y + pl.height };
            for (size_t k = 0; k < cv.size(); k++) {
                float t = (k + 1 == cv.size()) ? trainStats[i].time : (float)(k + 1) * 0.5f;
                Vector2 p = { pl.x + pl.width * std::min(1.0f, t / maxT), pl.y + pl.height * (1.0f - std::min(1.0f, cv[k] / (float)maxD)) };
                DrawLineEx(prev, p, 2.6f, rc3[i]); prev = p;
            }
            DrawCircleV(prev, 3.6f, rc3[i]);
        }
        for (int i = 0; i < 3; i++) { char lb[8]; std::snprintf(lb, sizeof(lb), "R%d", i + 1); float lx2 = gr.x + gr.width - 150 + i * 46.0f; DrawRectangleRounded({ lx2, gr.y + 6, 10, 10 }, 0.5f, 4, rc3[i]); ui.Text(lb, lx2 + 14, gr.y + 3, 12.5f, Pal::Muted, true); }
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
    int sec = (int)resultInfo.duration; std::snprintf(b, sizeof(b), "Ultimo round: %d:%02d   |   Vittorie totali: %d", sec / 60, sec % 60, save.wins); ui.TextC(b, r.x + r.width * 0.5f, r.y + 224, 15, Pal::Muted, false);
    if (ui.Button({ r.x + 36, r.y + r.height - 100, 244, 66 }, "RIGIOCA", Pal::Green, { 6, 30, 18, 255 }, 24)) StartNewMatch();
    if (ui.Button({ r.x + r.width - 280, r.y + r.height - 100, 244, 66 }, "LOBBY", Pal::PanelHi, Pal::Text, 22)) Go(GameState::LOBBY);
}


// ============================================================================
//  EDITOR PALLE (a mano o con l'AI) - vale per le palle del gioco e per quelle create con l'AI
// ============================================================================
static int ClampI(int v, int a, int b) { return v < a ? a : (v > b ? b : v); }
static float ClampF(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }

static void ApplyDraftTo(BallDef& dst, const BallDef& src) {
    if (!src.name.empty()) dst.name = src.name;
    dst.rarity = src.rarity; dst.color = src.color; dst.hp = 100; dst.dmg = ClampI(src.dmg, 0, 200);
    dst.speedMult = ClampF(src.speedMult, 0.3f, 3.0f); dst.baseRadius = ClampF(src.baseRadius, 0.6f, 2.0f);
    dst.power = ClampF(src.power, 0.2f, 4.0f); dst.regen = ClampF(src.regen, 0.0f, 100.0f); dst.shield = ClampI(src.shield, 0, 2000); dst.reflect = ClampI(src.reflect, 0, 200); dst.lifesteal = ClampF(src.lifesteal, 0.0f, 100.0f);
    dst.visualStyle = src.visualStyle.empty() ? "none" : src.visualStyle; dst.desc = src.desc; dst.scriptRules = src.scriptRules;
    if (dst.isCustom) dst.customPrompt = ScriptText(dst);   // il testo salvato resta coerente con quello che vedi
}

static std::string NewCustomId();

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
    editDraft.power = 1.0f;
    editDraft.power = 1.0f;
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
    g.text = "Stai modificando \"" + editDraft.name + "\". Dimmi cosa vuoi cambiare: statistiche, colore, aspetto o abilità. Esempi: \"più veloce e più grossa\", \"fai scudo blu\", \"aggiungi un laser ogni 5 secondi\".";
    chatHistory.push_back(g); chatInput.clear(); chatStick = true; nativeTarget = 0; aiEditMode = true; aiJobId++; aiRetried = false; liveActive = false; if (aiBusy.load()) AiCancel(); Warmup(); state = GameState::AI_CHAT; SND(SFX_CLICK);
    if (geminiApiKey.empty()) { keyModal = true; modalKey.clear(); modalError.clear(); modalOffer = false; }
}

void PallaGame::ApplyAiDraftToEditor() {
    editDraft.name = draftCustom.name; editDraft.rarity = draftCustom.rarity; editDraft.color = draftCustom.color; editDraft.hp = draftCustom.hp; editDraft.dmg = draftCustom.dmg;
    editDraft.speedMult = draftCustom.speedMult; editDraft.baseRadius = draftCustom.baseRadius; editDraft.visualStyle = draftCustom.visualStyle;
    editDraft.desc = draftCustom.desc; editDraft.scriptRules = draftCustom.scriptRules;
    editDraft.regen = draftCustom.regen; editDraft.shield = draftCustom.shield; editDraft.reflect = draftCustom.reflect; editDraft.lifesteal = draftCustom.lifesteal;
    aiEditMode = false; state = GameState::EDIT; SND(SFX_CLICK);
}

void PallaGame::ScreenEdit() {
    const InputState& in = ui.in; bool fieldClicked = false;
    DrawRectangle(0, 0, (int)std::ceil(W), 58, { 8, 12, 24, 235 }); DrawRectangle(0, 57, (int)std::ceil(W), 1, { 255, 255, 255, 26 });
    if (ui.Button({ 14, 9, 118, 40 }, "Annulla", Pal::PanelHi, Pal::Text, 16)) { Go(GameState::COLLECTION); return; }
    ui.Text("MODIFICA PALLA", 148, 9, 26, Pal::Text, true);
    ui.Text(editBuiltin ? "Palla del gioco: l'abilità integrata resta, puoi cambiare il resto e aggiungere regole" : "Palla creata con l'AI: puoi cambiare tutto", 150, 36, 12.5f, Pal::Muted);

    // ---------------- colonna sinistra: anteprima, nome, rarità, azioni ----------------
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

    // ---------------- colonna destra: schede ----------------
    float rx = 358, rw = W - rx - 14, by = H - 56.0f;
    { static const char* tabs[3] = { "STATISTICHE", "ASPETTO", "ABILITÀ" }; float tw = (rw - 16) / 3.0f;
      for (int i = 0; i < 3; i++) if (ui.Chip({ rx + i * (tw + 8), 66, tw, 32 }, tabs[i], i == 0 ? Pal::Red : (i == 1 ? Pal::Purple : Pal::Cyan), editTab == i, 13.5f)) editTab = i; }
    float top = 112.0f;

    if (editTab == 0) {
        // ---- statistiche: slider per spostarsi, - e + per il valore esatto (tieni premuto per ripetere) ----
        float colW = (rw - 20) / 2.0f, rowH = 62.0f;
        auto stat = [&](int id, const char* label, float v, float hmin, float hmax, float smin, float smax, float step, const char* fmt, Color c, Rectangle r, bool isInt, float& out) -> bool {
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
            out = nv; return changed;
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
          ui.Text("Le palle custom fanno danno al tocco se DMG > 0 (o forza SÌ/NO qui).", rx + 252, top + rowH * 4 + 11, 12.5f, Pal::Dim); }
        { float ey = top + rowH * 4 + 62; bool running = rateRunning.load() && rateKind.load() == 2;
          if (running) {
              ui.Bar({ rx, ey + 12, rw - 130, 14 }, (float)rateDone.load() / (float)std::max(1, rateTotal.load()), Pal::Cyan, { 36, 44, 70, 255 });
              char pb[40]; std::snprintf(pb, sizeof(pb), "Valuto la palla... %d/%d match", rateDone.load(), rateTotal.load()); ui.Text(pb, rx, ey + 32, 13, Pal::Muted);
              if (ui.Button({ rx + rw - 120, ey, 120, 38 }, "STOP", { 170, 40, 60, 255 }, WHITE, 15)) rateCancel.store(true);
          } else {
              if (ui.Button({ rx, ey, 240, 40 }, editRated ? "RIVALUTA POTENZA" : "VALUTA POTENZA", { 60, 60, 150, 255 }, WHITE, 15)) StartEditRate();
              if (editRated) {
                  bool stale = editRatedSnap != ScriptText(editDraft); char tl = TierLetter(editWinrate); Rarity sug = SuggestRarity(editWinrate);
                  char rb[160]; std::snprintf(rb, sizeof(rb), "Vince il %d%% dei match  -  Livello %c  -  Rarità suggerita: %s (ora: %s)", (int)std::floor(editWinrate * 100.0f + 0.5f), tl, RarityName(sug), RarityName(editDraft.rarity));
                  ui.Text(ui.Fit(rb, rw - 4, 14, true).c_str(), rx, ey + 50, 14, TierColor(tl), true);
                  if (stale) ui.Text("(valutazione precedente alle ultime modifiche: premi Rivaluta)", rx, ey + 70, 12.5f, Pal::Dim);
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
            Rectangle sr = { rx + i * (sws + 4), top + 16, sws, sws };
            DrawRectangleRounded(sr, 0.35f, 6, sw[i]);
            if (editDraft.color.r == sw[i].r && editDraft.color.g == sw[i].g && editDraft.color.b == sw[i].b) DrawRectangleRoundedLinesEx({ sr.x - 2, sr.y - 2, sr.width + 4, sr.height + 4 }, 0.35f, 6, 2, WHITE);
            if (ui.Click(sr)) editDraft.color = sw[i];

            Rectangle ar = { rx + halfW + 16 + i * (sws + 4), top + 16, sws, sws };
            DrawRectangleRounded(ar, 0.35f, 6, sw[i]);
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
        Rectangle df = { rx, dy2 + 16, rw, 40 };
        ui.Panel(df, 12, { 22, 30, 54, 255 }, editFocus == 2 ? Pal::Cyan : Pal::Border, 1.5f, false);
        { std::string ds = ui.Fit(editDraft.desc, rw - 28, 15); if (editDraft.desc.empty()) ui.Text("Cosa fa questa palla?", df.x + 14, df.y + 11, 15, Pal::Dim); else ui.Text(ds.c_str(), df.x + 14, df.y + 11, 15, Pal::Text);
          if (editFocus == 2 && blink) DrawRectangle((int)(df.x + 15 + (editDraft.desc.empty() ? 0.0f : ui.Measure(ds.c_str(), 15).x)), (int)(df.y + 9), 2, 22, Pal::Cyan); }
        if (ui.Click(df)) { fieldClicked = true;
#ifdef __ANDROID__
            nativeTarget = 4; OpenNativeInputDialog("Descrizione", editDraft.desc);
#else
            editFocus = 2;
#endif
        }
    } else {
        char rt[40]; std::snprintf(rt, sizeof(rt), "ABILITÀ (%d)", (int)editDraft.scriptRules.size()); ui.Text(rt, rx, top + 6, 13, Pal::Cyan, true);
        if (ui.Button({ rx + 92, top, 136, 28 }, "+ Nuova abilità", Pal::Green, { 6, 30, 18, 255 }, 12.5f)) { if (editDraft.scriptRules.size() < 32) OpenRuleEditor(-1); else SetToast("Massimo 32 abilità per palla"); }
        float bx = rx + rw;
        bx -= 84; if (ui.Button({ bx, top, 84, 28 }, "Sintassi", Pal::PanelHi, Pal::Gold, 12.5f)) { syntaxOpen = true; SND(SFX_CLICK); } bx -= 6;
        bx -= 118; if (ui.Button({ bx, top, 118, 28 }, "Codice / Python", Pal::PanelHi, Pal::Cyan, 12.5f)) {
            codePython = true;
            char hdr[240];
            std::snprintf(hdr, sizeof(hdr), "nome = \"%s\"\nhp = %d\ndanno = %d\nvelocita = %.2f\ntaglia = %.2f\ncolore = (%d,%d,%d)\nstile = \"%s\"\ncontatto = %d\n",
                editDraft.name.c_str(), editDraft.hp, editDraft.dmg, editDraft.speedMult, editDraft.baseRadius,
                (int)editDraft.color.r, (int)editDraft.color.g, (int)editDraft.color.b, editDraft.visualStyle.c_str(), editDraft.contactMode);
            codeBuf = std::string(hdr) + RulesToPython(editDraft.scriptRules);
            codeErr.clear(); codeOpen = true; SND(SFX_CLICK);
        } bx -= 6;
        bx -= 84; if (ui.Button({ bx, top, 84, 28 }, "Incolla", Pal::PanelHi, Pal::Text, 12.5f)) {
            ParsedBallScript ps = ParseAIScript(ClipGet());
            if (!ps.rules.empty()) { editDraft.scriptRules = ps.rules; SetToast(ps.warnings.empty() ? "Regole incollate" : "Regole incollate (" + std::to_string(ps.warnings.size()) + " ignorate)"); }
            else SetToast("Negli appunti non ci sono regole valide");
        }
        bx -= 6; bx -= 104; if (ui.Button({ bx, top, 104, 28 }, "Copia Python", Pal::PanelHi, Pal::Text, 12.5f)) { ClipSet(RulesToPython(editDraft.scriptRules)); SetToast("Codice Python copiato negli appunti"); }
        Rectangle list = { rx, top + 38, rw, std::max(60.0f, by - 10 - (top + 38)) };
        ui.Panel(list, 12, { 14, 20, 38, 255 }, { 50, 64, 100, 200 }, 1.2f, false);
        float rowH = 30, contentH = std::max(1, (int)editDraft.scriptRules.size()) * rowH + 8, maxScroll = std::max(0.0f, contentH - list.height);
        if (ui.enabled && ui.Inside(list, in.pos)) editScroll -= in.wheel * 40.0f;
        if (ui.enabled && in.down && ui.Inside(list, in.pressPos)) editScroll -= in.dragDy;
        editScroll = std::max(0.0f, std::min(maxScroll, editScroll));
        int del = -1; ui.ScissorBegin({ list.x + 2, list.y + 2, list.width - 4, list.height - 4 });
        if (editDraft.scriptRules.empty()) ui.Wrap(editBuiltin ? "Nessuna regola extra: la palla usa solo la sua abilità integrata. Premi «+ Nuova abilità» o usa «Modifica con AI»." : "Nessuna abilità. Premi «+ Nuova abilità» (a mano) o usa «Modifica con AI».", list.x + 14, list.y + 12, list.width - 28, 14, Pal::Dim);
        for (size_t i = 0; i < editDraft.scriptRules.size(); i++) {
            float ry = list.y + 6 + i * rowH - editScroll; if (ry + rowH < list.y || ry > list.y + list.height) continue;
            std::string sm = RuleSummary(editDraft.scriptRules[i]);
            ui.Text(ui.Fit(sm, list.width - 74, 14).c_str(), list.x + 14, ry + 5, 14, Pal::Text);
            if (ui.Click({ list.x + 4, ry, list.width - 64, rowH }) && ui.Inside(list, in.pos)) { OpenRuleEditor((int)i); }
            Rectangle xr = { list.x + list.width - 46, ry + 1, 34, 26 };
            if (ui.Button(xr, "X", { 120, 32, 48, 255 }, Pal::Text, 12.5f) && ui.Inside(list, in.pos)) del = (int)i;
        }
        ui.ScissorEnd();
        if (del >= 0) editDraft.scriptRules.erase(editDraft.scriptRules.begin() + del);
    }

    // ---------------- barra azioni ----------------
    if (editBuiltin && editTarget && editedIds.count(editTarget->id) && ui.Button({ lx, by, lw, 46 }, "Ripristina originale", { 90, 40, 30, 255 }, Pal::Text, 15)) { ResetEdit(); return; }
    float w3 = (rw - 24) / 3.0f;
    if (ui.Button({ rx, by, w3, 46 }, "PROVA", { 26, 110, 78, 255 }, WHITE, 19)) { StartTraining(editDraft, GameState::EDIT); return; }
    if (ui.Button({ rx + w3 + 12, by, w3, 46 }, "MODIFICA CON AI", Pal::Purple, WHITE, 16.5f)) { OpenAiForEdit(); return; }
    if (ui.Button({ rx + (w3 + 12) * 2, by, w3, 46 }, "SALVA", Pal::Green, { 6, 30, 18, 255 }, 20)) { SaveEdit(); return; }
    if (!in.down) { editHoldId = -1; editHoldFired = 0; editHoldT = 0; }
    if (in.released && !fieldClicked && in.dragDist < 14.0f && ui.enabled) editFocus = 0;
}


// ============================================================================
//  CAMPO DI PROVA: la tua palla (anche non salvata) contro un sacco fermo da 1000 HP, 3 round, uscita libera
// ============================================================================
void PallaGame::StartTraining(const BallDef& b, GameState returnTo) {
    trainBall = b; trainBall.isDummy = false; trainReturn = returnTo; trainRound = 1; for (auto& st : trainStats) st = TrainStat{}; for (auto& c : trainCurve) c.clear(); trainSettings = false;
    training = true; simSpeed = 1; StartTrainRound(); SND(SFX_CLICK);
}

// Costruisce l'avversario della prova secondo le impostazioni (sacco fermo/mobile con HP e scudo scelti, oppure una palla vera).
void PallaGame::BuildTrainOpponent() {
    if (trainCfg.kind == 2) {
        std::vector<const BallDef*> live; for (const auto& b : GetBallCatalog()) if (!b.deleted) live.push_back(&b);
        if (live.empty()) { trainCfg.kind = 0; }
        else { trainCfg.ballIdx = ((trainCfg.ballIdx % (int)live.size()) + (int)live.size()) % (int)live.size(); trainDummy = *live[trainCfg.ballIdx]; trainDummy.isDummy = false; trainDummy.frozen = false; trainDummy.deleted = false; trainOppMax = trainDummy.hp; return; }
    }
    trainDummy = BallDef{}; trainDummy.id = "__dummy"; trainDummy.isDummy = true; trainDummy.frozen = (trainCfg.kind == 0); trainDummy.hp = std::max(1, trainCfg.hp); trainDummy.shield = std::max(0, trainCfg.shield);
    trainDummy.dmg = 0; trainDummy.speedMult = (trainCfg.kind == 1) ? 0.7f : 0.0f; trainDummy.baseRadius = (trainCfg.kind == 1) ? 1.7f : 1.4f; trainDummy.color = { 148, 163, 184, 255 }; trainDummy.rarity = Rarity::Raro; trainDummy.visualStyle = "none";
    trainDummy.name = std::string(trainCfg.kind == 1 ? "Boss mobile " : "Sacco fermo ") + std::to_string(trainDummy.hp) + " HP"; trainDummy.desc = "Bersaglio per provare le palle."; trainOppMax = trainDummy.hp;
}

void PallaGame::StartTrainRound() {
    BuildTrainOpponent();
    float aim = ((float)(rand() % 1000) / 1000.0f - 0.5f) * 1.2f;   // mira un po' diversa a ogni round
    activeMatch.Init({ { &trainBall, nullptr } }, { { &trainDummy, nullptr } }, false, false, aim, 0, 0, 1.0f, 0.0f);
    activeMatch.training = true;   // niente morte improvvisa
    if (trainDummy.isDummy) for (auto& f : activeMatch.fighters) if (f.def->isDummy) { f.pos = { trainCfg.kind == 1 ? 3.0f : 0.0f, 0.0f }; f.anchor = f.pos; }   // sacco fermo al centro: le palle a contatto lo colpiscono piu' spesso
    trainCurve[std::max(0, std::min(2, trainRound - 1))].clear(); killCam = 0; killCamPlayed = false; state = GameState::ARENA;
}

void PallaGame::OnTrainRoundEnded() {
    int dh = trainOppMax; bool killed = false;
    for (const auto& f : activeMatch.fighters) if (f.team == 1 && !f.isMinion) { dh = std::max(0, f.hp); killed = f.hp <= 0; break; }
    TrainStat st; st.time = activeMatch.time; st.dmg = std::max(0, trainOppMax - dh); st.oppMax = trainOppMax; st.killed = killed;
    int idx = std::max(0, std::min(2, trainRound - 1)); trainStats[idx] = st; trainCurve[idx].push_back((float)st.dmg); SND(killed ? SFX_WIN : SFX_CLICK);
    if (trainRound >= 3) state = GameState::RESULT;
    else { trainRound++; roundBannerTimer = 1.6f; state = GameState::ROUND_END; }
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


// ============================================================================
//  Duplica / elimina / condividi / importa palle
// ============================================================================
static std::string NewCustomId() {
    static int counter = 0; counter++;
    return "custom_" + std::to_string((long long)std::time(nullptr)) + "_" + std::to_string(counter) + "_" + std::to_string((int)GetBallCatalog().size());
}

// Testo di condivisione: formato AI + eventuale abilita' integrata (cosi' una copia di una palla del gioco mantiene il suo potere).
static std::string ShareText(const BallDef& d) {
    std::string t = "PALLA-VS-PALLA v1\n" + ScriptText(d);
    if (!d.isCustom || !d.abilityId.empty()) t += "ABILITY: " + d.ability() + "\n";
    return t;
}

static bool ParseShareText(const std::string& text, BallDef& out) {
    if (text.size() < 20 || text.size() > 12000) return false;
    ParsedBallScript ps = ParseAIScript(text);
    if (ps.name.empty() || !HasKeyLine(text, "NAME")) return false;
    BallDef b; b.isCustom = true; b.name = ps.name; b.rarity = ps.rarity; b.hp = ps.hp; b.dmg = ps.dmg; b.speedMult = ps.speed; b.baseRadius = ps.size;
    b.color = ps.color; b.visualStyle = ps.style; b.scriptRules = ps.rules; b.desc = ps.chatMsg;
    b.regen = ps.regen; b.shield = ps.shield; b.reflect = ps.reflect; b.lifesteal = ps.lifesteal; b.power = ps.power;
    std::istringstream is(text); std::string l;
    while (std::getline(is, l)) {
        size_t i = 0; while (i < l.size() && (l[i] == ' ' || l[i] == '*')) i++;
        if (l.compare(i, 8, "ABILITY:") == 0) { std::string id = l.substr(i + 8); while (!id.empty() && (id[0] == ' ')) id.erase(0, 1); while (!id.empty() && (id.back() == '\r' || id.back() == ' ')) id.pop_back();
            for (const auto& c : GetBallCatalog()) if (!c.isCustom && c.id == id) { b.abilityId = id; break; } }   // solo abilita' che esistono davvero
    }
    if (b.desc.empty()) b.desc = "Palla importata";
    ApplyDraftTo(b, b); out = b; return true;
}

void PallaGame::ShareBall(const BallDef& b) { ClipSet(ShareText(b)); SetToast("Palla copiata negli appunti: incollala dove vuoi (poi \"Importa palla\")"); SND(SFX_CLICK); }

void PallaGame::DuplicateBall(const BallDef& src) {
    BallDef b = src; b.id = NewCustomId(); b.isCustom = true; b.deleted = false; b.isDummy = false; b.frozen = false;
    if (!src.isCustom || !src.abilityId.empty()) b.abilityId = src.ability(); else b.abilityId.clear();   // la copia di una palla del gioco ne mantiene l'abilita'
    b.name = (src.name.size() > 12 ? src.name.substr(0, 12) : src.name) + " (copia)";
    b.customPrompt = ScriptText(b); GetBallCatalog().push_back(b); WriteCustomBalls();
    spriteQueue.push_back(&GetBallCatalog().back()); SetToast("Copia creata: ora puoi modificarla"); OpenEditor(&GetBallCatalog().back());
}

bool PallaGame::ImportBall() {
    BallDef b; if (!ParseShareText(ClipGet(), b)) { SetToast("Negli appunti non c'è una palla valida"); return false; }
    b.id = NewCustomId(); b.customPrompt = ScriptText(b); GetBallCatalog().push_back(b); WriteCustomBalls();
    spriteQueue.push_back(&GetBallCatalog().back()); SetToast("Importata: " + b.name); SND(SFX_WIN); return true;
}

void PallaGame::DeleteBall(BallDef* b) {
    if (!b || !b->isCustom) return;
    b->deleted = true; WriteCustomBalls(); SetToast("Palla \"" + b->name + "\" eliminata"); editTarget = nullptr; delConfirm = 0; state = GameState::COLLECTION; SND(SFX_KO);
}


// ============================================================================
//  CLASSIFICA DI POTENZA e valutazione di una palla (match simulati in un thread, senza grafica)
// ============================================================================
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
    SetToast(changed > 0 ? "Rarità aggiornata su " + std::to_string(changed) + " palle AI" : "Le tue palle AI hanno già la rarità giusta");
}

void PallaGame::ScreenTier() {
    DrawRectangleGradientH(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 5, 8, 18, 170 }, { 5, 8, 18, 70 });
    TopBar("", true); Rail();
    float cx = 236, cw = W - cx - 16; bool running = rateRunning.load() && rateKind.load() == 1;
    ui.Text("CLASSIFICA DI POTENZA", cx, 74, 24, Pal::Gold, true);
    ui.Text("Ogni palla affronta 14 avversari casuali tra le palle originali. Le soglie delle rarità arrivano da quelle palle.", cx, 104, 13.5f, Pal::Muted);
    if (running) {
        ui.Bar({ cx, 134, cw - 150, 18 }, (float)rateDone.load() / (float)std::max(1, rateTotal.load()), Pal::Cyan, { 36, 44, 70, 255 });
        char pb[64]; std::snprintf(pb, sizeof(pb), "Calcolo in corso... %d/%d match", rateDone.load(), rateTotal.load()); ui.Text(pb, cx, 156, 13.5f, Pal::Muted);
        if (ui.Button({ cx + cw - 140, 126, 140, 38 }, "STOP", { 170, 40, 60, 255 }, WHITE, 15)) rateCancel.store(true);
    } else {
        if (ui.Button({ cx, 126, 250, 40 }, rateHave ? "RICALCOLA CLASSIFICA" : "CALCOLA CLASSIFICA", Pal::Green, { 6, 30, 18, 255 }, 15)) StartTierJob();
        bool anyCustom = false; for (const auto& b : GetBallCatalog()) if (b.isCustom && !b.deleted) anyCustom = true;
        if (ui.Button({ cx + 262, 126, 320, 40 }, "ALLINEA RARITÀ DELLE MIE PALLE AI", Pal::PanelHi, Pal::Gold, 14, !rateHave || !anyCustom)) ApplySuggestedRarities();
    }
    Rectangle area = { cx, 176, cw, H - 176 - 10 };
    ui.Panel(area, 14, { 12, 18, 34, 235 }, Pal::Border, 1.2f, false);
    if (!rateHave) { ui.Wrap("Premi CALCOLA CLASSIFICA per misurare la potenza di tutte le palle (circa 10-30 secondi). Vedrai chi vince di più, un livello da S a D e la rarità che meriterebbe ogni palla.", area.x + 24, area.y + 24, area.width - 48, 15, Pal::Dim); return; }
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
        const Row& r = rows[i]; Rectangle rr = { area.x + 8, y, area.width - 16, rowH - 6 }; char tl = TierLetter(r.wr); Rarity sug = SuggestRarity(r.wr);
        DrawRectangleRounded(rr, 0.22f, 8, (i & 1) ? Color{ 20, 28, 50, 255 } : Color{ 17, 24, 44, 255 });
        char nb[12]; std::snprintf(nb, sizeof(nb), "%d", (int)i + 1); ui.TextC(nb, rr.x + 24, rr.y + rr.height * 0.5f, 16, Pal::Muted, true);
        const RenderTexture2D* rt = GetSprite(r.d); Rectangle sp = { rr.x + 46, rr.y + 1, rr.height - 2, rr.height - 2 };
        if (rt) DrawSprite(*rt, sp); else ui.Orb(sp.x + sp.width * 0.5f, sp.y + sp.height * 0.5f, 14, r.d->color);
        float nx = rr.x + 46 + rr.height + 8; ui.Text(ui.Fit(r.d->name, 190, 16, true).c_str(), nx, rr.y + 8, 16, Pal::Text, true);
        if (r.d->isCustom) ui.Pill({ nx, rr.y + 29, 28, 16 }, "AI", Pal::Cyan, { 8, 22, 34, 255 }, 10.5f);
        float px = nx + 200; const char* an = RarityName(r.d->rarity); float aw = ui.Measure(an, 11.5f, true).x + 18;
        ui.Pill({ px, rr.y + 17, aw, 20 }, an, RarityColor(r.d->rarity), (r.d->rarity == Rarity::Ultra || r.d->rarity == Rarity::Leggendario || r.d->rarity == Rarity::Raro) ? Color{ 12, 16, 28, 255 } : WHITE, 11.5f);
        float sx = px + 112;
        if (sug != r.d->rarity) { ui.Text(">", sx, rr.y + 14, 18, Pal::Gold, true); const char* sn = RarityName(sug); float sw = ui.Measure(sn, 11.5f, true).x + 18;
            DrawRectangleRounded({ sx + 20, rr.y + 17, sw, 20 }, 1.0f, 8, A(RarityColor(sug), 0.25f)); DrawRectangleRoundedLinesEx({ sx + 20, rr.y + 17, sw, 20 }, 1.0f, 8, 1.5f, Pal::Gold); ui.TextC(sn, sx + 20 + sw * 0.5f, rr.y + 27, 11.5f, Pal::Gold, true); }
        else ui.Text("in linea", sx + 4, rr.y + 17, 13, Pal::Dim);
        float bx = sx + 150, bw = std::max(60.0f, rr.x + rr.width - 120 - bx);
        ui.Bar({ bx, rr.y + 19, bw, 14 }, r.wr, TierColor(tl), { 36, 44, 70, 255 });
        char pc[16]; std::snprintf(pc, sizeof(pc), "%d%%", (int)std::floor(r.wr * 100.0f + 0.5f)); ui.TextR(pc, rr.x + rr.width - 58, rr.y + 14, 17, Pal::Text, true);
        char tls[2] = { tl, 0 }; DrawCircleV({ rr.x + rr.width - 28, rr.y + rr.height * 0.5f }, 18, A(TierColor(tl), 0.22f)); ui.TextC(tls, rr.x + rr.width - 28, rr.y + rr.height * 0.5f, 22, TierColor(tl), true);
    }
    ui.ScissorEnd();
}


// Riga statistica con slider e pulsanti - / + (tieni premuto per scorrere veloce). Ritorna il nuovo valore.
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

// Impostazioni della prova: avversario, HP e scudo del sacco. La partita e' in pausa finche' e' aperto.
void PallaGame::TrainSettingsModal() {
    ui.enabled = true; DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 3, 5, 12, 190 });
    Rectangle r = { W * 0.5f - 290, std::max(10.0f, H * 0.5f - 215), 580, 430 }; ui.Panel(r, 22, { 16, 23, 42, 255 }, A(Pal::Gold, 0.7f), 1.8f);
    ui.Text("Impostazioni della prova", r.x + 26, r.y + 18, 22, Pal::Text, true);
    ui.Text("Il round riparte da capo con le nuove impostazioni.", r.x + 26, r.y + 48, 13.5f, Pal::Muted);
    static const char* kn[3] = { "Sacco fermo", "Boss mobile", "Palla del gioco" }; float cw = (r.width - 52 - 16) / 3.0f;
    for (int i = 0; i < 3; i++) if (ui.Chip({ r.x + 26 + i * (cw + 8), r.y + 78, cw, 34 }, kn[i], i == 2 ? Pal::Red : Pal::Cyan, trainCfg.kind == i, 14)) trainCfg.kind = i;
    float y = r.y + 128;
    if (trainCfg.kind < 2) {
        bool ch = false; float v = StatRow(901, "VITA DEL BERSAGLIO", (float)trainCfg.hp, 10, 20000, 100, 3000, 50, "%.0f", Pal::Red, { r.x + 26, y, r.width - 52, 62 }, true, &ch); if (ch) trainCfg.hp = (int)v;
        v = StatRow(902, "SCUDO DEL BERSAGLIO", (float)trainCfg.shield, 0, 5000, 0, 1000, 25, "%.0f", { 56, 189, 248, 255 }, { r.x + 26, y + 70, r.width - 52, 62 }, true, &ch); if (ch) trainCfg.shield = (int)v;
        ui.Wrap(trainCfg.kind == 1 ? "Il boss di prova si muove e rimbalza ma non fa danno: utile per provare mira, proiettili e inseguimenti." : "Il sacco fermo sta al centro e non fa danno: ideale per misurare i danni al secondo.", r.x + 26, y + 142, r.width - 52, 13.5f, Pal::Dim);
    } else {
        std::vector<const BallDef*> live; for (const auto& b : GetBallCatalog()) if (!b.deleted) live.push_back(&b);
        if (!live.empty()) {
            trainCfg.ballIdx = ((trainCfg.ballIdx % (int)live.size()) + (int)live.size()) % (int)live.size(); const BallDef* o = live[trainCfg.ballIdx];
            Rectangle card = { r.x + 26, y, r.width - 52, 96 }; ui.Panel(card, 14, { 22, 30, 54, 255 }, A(RarityColor(o->rarity), 0.6f), 1.5f, false);
            if (ui.Button({ card.x + 8, card.y + 28, 40, 40 }, "<", Pal::PanelHi, Pal::Text, 20)) trainCfg.ballIdx--;
            if (ui.Button({ card.x + card.width - 48, card.y + 28, 40, 40 }, ">", Pal::PanelHi, Pal::Text, 20)) trainCfg.ballIdx++;
            const RenderTexture2D* rt = GetSprite(o); Rectangle sp = { card.x + 62, card.y + 4, 88, 88 }; if (rt) DrawSprite(*rt, sp); else ui.Orb(sp.x + 44, sp.y + 44, 22, o->color);
            ui.Text(ui.Fit(o->name, card.width - 230, 20, true).c_str(), card.x + 162, card.y + 18, 20, Pal::Text, true);
            char sb[64]; std::snprintf(sb, sizeof(sb), "HP %d    DMG %d    %s", o->hp, o->dmg, RarityName(o->rarity)); ui.Text(sb, card.x + 162, card.y + 50, 14, { 150, 190, 240, 255 }, true);
            char ib[24]; std::snprintf(ib, sizeof(ib), "%d / %d", trainCfg.ballIdx + 1, (int)live.size()); ui.TextC(ib, card.x + card.width - 28, card.y + 82, 12.5f, Pal::Dim, false);
        }
        ui.Wrap("L'avversario combatte davvero: può farti danno e persino batterti. Utile per confrontare due palle una contro l'altra.", r.x + 26, y + 110, r.width - 52, 13.5f, Pal::Dim);
    }
    if (ui.Button({ r.x + 26, r.y + r.height - 70, 330, 52 }, "APPLICA E RIAVVIA IL ROUND", Pal::Green, { 6, 30, 18, 255 }, 17)) { trainSettings = false; StartTrainRound(); SND(SFX_CLICK); return; }
    if (ui.Button({ r.x + r.width - 186, r.y + r.height - 70, 160, 52 }, "Chiudi", Pal::PanelHi, Pal::Text, 17)) { trainSettings = false; SND(SFX_CLICK); }
}


// ============================================================================
//  IMPOSTAZIONI
// ============================================================================
void PallaGame::ScreenSettings() {
    DrawRectangle(0, 0, (int)std::ceil(W), 58, { 8, 12, 24, 235 }); DrawRectangle(0, 57, (int)std::ceil(W), 1, { 255, 255, 255, 26 });
    if (ui.Button({ 14, 9, 118, 40 }, "Indietro", Pal::PanelHi, Pal::Text, 16)) { Go(GameState::LOBBY); return; }
    ui.Text("IMPOSTAZIONI", 148, 14, 26, Pal::Text, true);
    Rectangle r = { W * 0.5f - 340, 74, 680, H - 90 }; ui.Panel(r, 20, { 14, 20, 38, 240 }, Pal::Border, 1.3f);
    float x = r.x + 30, w = r.width - 60, y = r.y + 22; bool ch = false;
    float v = StatRow(950, "VOLUME DEGLI EFFETTI", opt.volume * 100.0f, 0, 100, 0, 100, 5, "%.0f", Pal::Cyan, { x, y, w - 150, 62 }, true, &ch); if (ch) { opt.volume = v / 100.0f; ApplySettings(); WriteSettings(); }
    if (ui.Button({ x + w - 130, y + 14, 130, 40 }, soundOn ? "Audio ON" : "Audio OFF", soundOn ? Color{ 28, 92, 62, 255 } : Pal::PanelHi, Pal::Text, 15)) { soundOn = !soundOn; WriteSettings(); }
    y += 84; ui.Text("FLUIDITÀ (FOTOGRAMMI AL SECONDO)", x, y, 12, Pal::Muted, true);
    static const int fpsv[3] = { 30, 60, 120 }; static const char* fpsn[3] = { "30  (risparmio)", "60  (consigliato)", "120  (schermi veloci)" };
    for (int i = 0; i < 3; i++) if (ui.Chip({ x + i * ((w - 16) / 3.0f + 8), y + 18, (w - 16) / 3.0f, 34 }, fpsn[i], Pal::Green, opt.fps == fpsv[i], 13.5f)) { opt.fps = fpsv[i]; ApplySettings(); WriteSettings(); }
    ui.Text("Su 120 il gioco è più fluido ma consuma più batteria.", x, y + 58, 12.5f, Pal::Dim);
    y += 94; ui.Text("TEMA DELL'ARENA", x, y, 12, Pal::Muted, true);
    static const char* thn[4] = { "Neon", "Lava", "Ghiaccio", "Foresta" }; const Color thc[4] = { Pal::Cyan, Pal::Orange, { 150, 220, 255, 255 }, Pal::Green };
    for (int i = 0; i < 4; i++) if (ui.Chip({ x + i * ((w - 24) / 4.0f + 8), y + 18, (w - 24) / 4.0f, 34 }, thn[i], thc[i], opt.theme == i, 14)) { opt.theme = i; ApplySettings(); WriteSettings(); }
    y += 74;
    if (ui.Button({ x, y, w / 2 - 6, 42 }, opt.killcam ? "Rallenty ultimo colpo: SÌ" : "Rallenty ultimo colpo: NO", opt.killcam ? Color{ 28, 92, 62, 255 } : Pal::PanelHi, Pal::Text, 14)) { opt.killcam = !opt.killcam; WriteSettings(); }
    if (ui.Button({ x + w / 2 + 6, y, w / 2 - 6, 42 }, opt.vibration ? "Vibrazione: SÌ" : "Vibrazione: NO", opt.vibration ? Color{ 28, 92, 62, 255 } : Pal::PanelHi, Pal::Text, 14)) { opt.vibration = !opt.vibration; WriteSettings(); if (opt.vibration) NativeVibrate(40); }
    y += 50;
    if (ui.Button({ x, y, w / 2 - 6, 40 }, opt.musicOn ? "Musica: SÌ" : "Musica: NO", opt.musicOn ? Color{ 28, 92, 62, 255 } : Pal::PanelHi, Pal::Text, 14)) { opt.musicOn = !opt.musicOn; WriteSettings(); }
    if (ui.Button({ x + w / 2 + 6, y, w / 2 - 6, 40 }, opt.freePick ? "Scelta palla: Scegli tu (tutte)" : "Scelta palla: 3 casuali", opt.freePick ? Color{ 34, 72, 128, 255 } : Pal::PanelHi, Pal::Text, 13.5f)) { opt.freePick = !opt.freePick; WriteSettings(); }
    y += 48;
    if (ui.Button({ x, y, w, 40 }, opt.skipAim ? "Fase di mira: SALTATA (subito in battaglia!)" : "Fase di mira: ATTIVA (4s prima di partire)", opt.skipAim ? Color{ 28, 92, 62, 255 } : Pal::PanelHi, Pal::Text, 14)) { opt.skipAim = !opt.skipAim; WriteSettings(); }
}


// Test della rete: DNS e HTTPS verso Gemini con i tempi, per capire se il problema e' il telefono/la rete o altro.
void PallaGame::DiagModal() {
    ui.enabled = true; DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 3, 5, 12, 190 });
    Rectangle r = { W * 0.5f - 290, std::max(10.0f, H * 0.5f - 190), 580, 380 }; ui.Panel(r, 22, { 16, 23, 42, 255 }, A(Pal::Cyan, 0.7f), 1.8f);
    ui.Text("Test della rete", r.x + 26, r.y + 18, 22, Pal::Text, true);
    std::string t; { std::lock_guard<std::mutex> lk(g_diagMx); t = g_diagText; }
    bool busy = g_diagBusy.load();
    if (busy) { char b[48]; std::snprintf(b, sizeof(b), "Controllo in corso%.*s", 1 + (int)(globalTime * 3.0f) % 3, "..."); ui.Text(b, r.x + 26, r.y + 64, 17, Pal::Cyan); }
    else ui.Wrap(t.empty() ? "Nessun risultato." : t, r.x + 26, r.y + 64, r.width - 52, 16, Pal::Text, true, false, 8);
    ui.Wrap("Se DNS o HTTPS danno errore, il problema è la connessione del telefono (Wi-Fi, DNS privato, VPN, blocca-pubblicità o risparmio dati). Se sono ok ma l'AI fallisce, mandami il messaggio d'errore completo.", r.x + 26, r.y + r.height - 150, r.width - 52, 13.5f, Pal::Dim);
    if (ui.Button({ r.x + 26, r.y + r.height - 70, 200, 50 }, "Riprova", Pal::Cyan, { 6, 24, 34, 255 }, 17, busy)) StartDiag();
    if (ui.Button({ r.x + r.width - 186, r.y + r.height - 70, 160, 50 }, "Chiudi", Pal::PanelHi, Pal::Text, 17)) diagOpen = false;
}


// ============================================================================
//  EDITOR MANUALE DELLE ABILITA' (senza AI): QUANDO scatta, COSA fa, con quali PARAMETRI
// ============================================================================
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
const CondP kConds[10] = { { "Vita sotto 75%", "hppct<75" }, { "Vita sotto 50%", "hppct<50" }, { "Vita sotto 25%", "hppct<25" }, { "Vita sopra 75%", "hppct>75" }, { "Nemico vicino", "dist<4" },
                           { "Nemico lontano", "dist>7" }, { "Nemico quasi morto", "ehppct<30" }, { "Dopo 10 secondi", "time>10" }, { "Dopo 3 rimbalzi", "bounces>=3" }, { "Dopo 5 colpi dati", "hits>=5" } };
struct PosP { const char* label; const char* x; const char* y; };
const PosP kPos[4] = { { "Sul nemico", "ex", "ey" }, { "Su di me", "x", "y" }, { "Al centro", "0", "0" }, { "A caso", "rand(-5,5)", "rand(-5,5)" } };
const PosP kGrav[4] = { { "Verso il basso", "0", "9" }, { "Verso l'alto", "0", "-9" }, { "Verso sinistra", "-9", "0" }, { "Verso destra", "9", "0" } };
const char* kStatId[9] = { "hp", "maxhp", "dmg", "speed", "r", "blades", "shield", "regen", "reflect" };
const char* kStatNm[9] = { "Vita", "Vita massima", "Danno", "Velocità", "Taglia", "Lame", "Scudo", "Rigenerazione", "Riflesso" };
const char* kHazId[8] = { "web", "darkweb", "frost", "acid", "shackle", "dice", "spike", "bomb" };
const char* kHazNm[8] = { "Ragnatela", "Rag. scura", "Ghiaccio", "Acido", "Catene", "Dadi", "Spuntoni", "Bomba" };
std::string FmtNum(float v, bool isInt) { char b[24]; if (isInt) std::snprintf(b, sizeof(b), "%d", (int)std::floor(v + 0.5f)); else { std::snprintf(b, sizeof(b), "%.2f", v); std::string t = b; while (t.size() > 1 && t.back() == '0') t.pop_back(); if (!t.empty() && t.back() == '.') t.pop_back(); return t; } return b; }
bool IsNum(const std::string& s, float& out) { if (s.empty()) return false; char* e = nullptr; float v = std::strtof(s.c_str(), &e); if (e == s.c_str() || *e != '\0') return false; out = v; return true; }
const ActUi* FindAct(const std::string& name) { for (int i = 0; i < kNumActs; i++) if (name == kActs[i].name) return &kActs[i]; return nullptr; }
// valori sensati quando si sceglie un'azione
void ActDefaults(ScriptRule& r, const ActUi& a) {
    ScriptRule d; d.trig = r.trig; d.cond = r.cond; d.interval = r.interval; d.once = r.once; d.act = ParseActName(a.name); r = d;
    std::string n = a.name;
    if (n == "PROJ") { r.amt = "8"; r.cnt = "1"; r.spd = "13"; r.rad = "0.28"; }
    else if (n == "LASER") { r.amt = "8"; r.cnt = "2"; r.bnc = 2; }
    else if (n == "ULTRA_BEAM") { r.amt = "3"; r.dur = "2"; r.bnc = 2; }
    else if (n == "DAMAGE") r.amt = "10";
    else if (n == "EXPLODE" || n == "SHOCKWAVE") { r.amt = "15"; r.rad = "3"; }
    else if (n == "HEAL") r.amt = "10";
    else if (n == "STEAL_HP") r.amt = "8";
    else if (n == "ADD_STAT") { r.strArg = "shield"; r.amt = "20"; }
    else if (n == "TELEPORT") r.target = "behind";
    else if (n == "DASH") r.spd = "22";
    else if (n == "INVERT_VEL") r.target = "enemy";
    else if (n == "SET_POS") { r.x = "0"; r.y = "0"; }
    else if (n == "SET_VEL") { r.x = "9"; r.y = "0"; }
    else if (n == "STUN" || n == "SLOW") r.dur = "1.5";
    else if (n == "POISON") { r.amt = "4"; r.dur = "4"; }
    else if (n == "PULL" || n == "PUSH") r.spd = "20";
    else if (n == "TIME_SCALE") { r.amt = "0"; r.dur = "2"; }
    else if (n == "GRAVITY_FLIP") { r.dur = "2"; r.x = "0"; r.y = "9"; }
    else if (n == "BLACK_HOLE") { r.x = "ex"; r.y = "ey"; r.amt = "4"; r.dur = "3"; r.rad = "3"; r.spd = "12"; }
    else if (n == "WALL_BARRIER") { r.x = "0"; r.y = "0"; r.dur = "3"; r.w = "4"; r.h = "1"; }
    else if (n == "HAZARD") { r.strArg = "bomb"; r.x = "ex"; r.y = "ey"; r.amt = "10"; r.rad = "1"; r.dur = "3"; }
    else if (n == "SPAWN_MINION") { r.cnt = "2"; r.amt = "25"; }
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
    ui.enabled = true; const InputState& in = ui.in; (void)in;
    DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 3, 5, 12, 200 });
    Rectangle r = { W * 0.5f - 360, std::max(8.0f, H * 0.5f - 275), 720, std::min(550.0f, H - 16.0f) }; ui.Panel(r, 22, { 16, 23, 42, 255 }, A(Pal::Green, 0.7f), 1.8f);
    ui.Text(ruleIdx < 0 ? "Nuova abilità" : "Modifica abilità", r.x + 24, r.y + 14, 22, Pal::Text, true);
    ui.Text(ui.Fit(RuleSummary(ruleDraft), r.width - 48, 14).c_str(), r.x + 24, r.y + 44, 14, Pal::Cyan, true);
    static const char* pages[3] = { "1  QUANDO", "2  COSA FA", "3  PARAMETRI" }; float tw = (r.width - 48 - 16) / 3.0f;
    for (int i = 0; i < 3; i++) if (ui.Chip({ r.x + 24 + i * (tw + 8), r.y + 68, tw, 32 }, pages[i], Pal::Green, rulePage == i, 13.5f)) rulePage = i;
    float x = r.x + 24, w = r.width - 48, y = r.y + 114, footY = r.y + r.height - 66;
    // selezione a chip: ritorna l'indice premuto o -1
    auto chips = [&](float cy, int n, int cols, int sel, const std::function<const char*(int)>& label, Color c) -> int {
        int hit = -1; float cw = (w - (cols - 1) * 8.0f) / cols;
        for (int i = 0; i < n; i++) { Rectangle cr = { x + (i % cols) * (cw + 8), cy + (i / cols) * 36.0f, cw, 30 }; if (ui.Chip(cr, label(i), c, sel == i, 12.5f)) hit = i; }
        return hit;
    };
    auto rows = [](int n, int cols) { return (n + cols - 1) / cols; };
    auto numRow = [&](int id, const char* label, std::string& field, float def, float mn, float mx, float step, bool isInt, Rectangle rr) {
        float cur; if (!IsNum(field, cur)) {
            ui.Text(label, rr.x + 2, rr.y, 12, Pal::Muted, true); ui.Text(ui.Fit("formula: " + field, rr.width - 130, 13).c_str(), rr.x + 2, rr.y + 24, 13, Pal::Gold);
            if (ui.Button({ rr.x + rr.width - 120, rr.y + 16, 120, 30 }, "Usa un numero", Pal::PanelHi, Pal::Text, 12)) field = FmtNum(def, isInt); return; }
        bool ch = false; float v = StatRow(id, label, std::max(mn, std::min(mx, cur)), mn, mx, mn, mx, step, isInt ? "%.0f" : "%.2f", Pal::Cyan, rr, isInt, &ch); if (ch) field = FmtNum(v, isInt);
    };

    if (rulePage == 0) {   // ---------- QUANDO ----------
        ui.Text("QUANDO SCATTA", x, y, 12, Pal::Green, true); y += 18;
        int t = chips(y, 10, 5, (int)ruleDraft.trig, [&](int i) { return kTrigName[i]; }, Pal::Cyan); if (t >= 0) ruleDraft.trig = (VmTrig)t; y += rows(10, 5) * 36.0f + 4;
        ui.Text(kTrigTip[(int)ruleDraft.trig], x, y, 13, Pal::Muted); y += 26;
        if (ruleDraft.trig == VmTrig::EVERY) numRow(801, "OGNI QUANTI SECONDI", ruleDraft.interval, 2.0f, 0.05f, 60.0f, 0.1f, false, { x, y, w - 150, 62 });
        if (ruleDraft.trig == VmTrig::EVERY && ui.Button({ x + w - 138, y + 16, 138, 32 }, "Formula", Pal::PanelHi, Pal::Gold, 13)) { ruleTextTarget = 3; nativeTarget = 6; OpenNativeInputDialog("Intervallo (es. 1.5 o 2-hppct/100)", ruleDraft.interval); }
        if (ruleDraft.trig == VmTrig::WHEN) {
            ui.Text("CONDIZIONE", x, y, 12, Pal::Green, true); y += 18; int sel = -1; for (int i = 0; i < 10; i++) if (ruleDraft.cond == kConds[i].expr) sel = i;
            int c = chips(y, 10, 5, sel, [&](int i) { return kConds[i].label; }, Pal::Orange); if (c >= 0) ruleDraft.cond = kConds[c].expr; y += rows(10, 5) * 36.0f + 4;
            ui.Text(("Formula attuale:  " + ruleDraft.cond).c_str(), x, y + 4, 13, Pal::Gold);
            if (ui.Button({ x + w - 160, y - 2, 160, 28 }, "Modifica formula", Pal::PanelHi, Pal::Gold, 12.5f)) { ruleTextTarget = 1; nativeTarget = 6; OpenNativeInputDialog("Condizione (es. hppct<40 && dist<5)", ruleDraft.cond); }
            y += 26;
        }
        float fy = std::max(y + 8, r.y + 332.0f);
        if (ui.Chip({ x, fy, 210, 32 }, ruleDraft.once ? "Una sola volta: SÌ" : "Una sola volta: NO", Pal::Gold, ruleDraft.once, 13)) ruleDraft.once = !ruleDraft.once;
        { float rv = (float)ruleDraft.repeat; bool rch = false; rv = StatRow(809, "RIPETI VOLTE", rv, 1, 30, 1, 30, 1, "%.0f", Pal::Purple, { x + 230, fy - 14, w - 230, 58 }, true, &rch); if (rch) ruleDraft.repeat = (int)rv; }
    } else if (rulePage == 1) {   // ---------- COSA FA ----------
        ui.Text("CATEGORIA", x, y, 12, Pal::Green, true); y += 18;
        int c = chips(y, 6, 3, ruleCat, [&](int i) { return kCatName[i]; }, Pal::Purple); if (c >= 0) ruleCat = c; y += rows(6, 3) * 36.0f + 8;
        ui.Text("AZIONE", x, y, 12, Pal::Green, true); y += 18;
        std::vector<int> idx; for (int i = 0; i < kNumActs; i++) if (kActs[i].cat == ruleCat) idx.push_back(i); int sel = -1; for (size_t k = 0; k < idx.size(); k++) if (ruleDraft.act == ParseActName(kActs[idx[k]].name)) sel = (int)k;
        int a = chips(y, (int)idx.size(), 3, sel, [&](int k) { return kActs[idx[k]].label; }, Pal::Cyan); if (a >= 0) ActDefaults(ruleDraft, kActs[idx[a]]);
    } else {   // ---------- PARAMETRI ----------
        const ActUi* a = FindAct(VmActName(ruleDraft.act)); if (!a) a = &kActs[0];
        ui.Text(a->label, x, y, 17, Pal::Text, true); y += 28;
        if (a->chips & CH_TGT_ES) { ui.Text("SU CHI", x, y, 12, Pal::Green, true); y += 16; int sel = (ruleDraft.target == "self") ? 1 : 0; static const char* nm[2] = { "Il nemico", "Me stesso" };
            int c = chips(y, 2, 2, sel, [&](int i) { return nm[i]; }, Pal::Cyan); if (c >= 0) ruleDraft.target = (c == 1) ? (std::string(a->name) == "INVERT_VEL" ? "self" : "self") : (std::string(a->name) == "INVERT_VEL" ? "enemy" : "nearest"); y += 38; }
        if (a->chips & CH_TGT_NA) { ui.Text("SU CHI", x, y, 12, Pal::Green, true); y += 16; int sel = (ruleDraft.target == "all") ? 1 : 0; static const char* nm[2] = { "Il nemico", "Tutti (anche me)" };
            int c = chips(y, 2, 2, sel, [&](int i) { return nm[i]; }, Pal::Cyan); if (c >= 0) ruleDraft.target = (c == 1) ? "all" : "nearest"; y += 38; }
        if (a->chips & CH_STAT) { ui.Text("COSA POTENZIA (valore negativo = toglie)", x, y, 12, Pal::Green, true); y += 16; int sel = -1; for (int i = 0; i < 9; i++) if (ruleDraft.strArg == kStatId[i]) sel = i;
            int c = chips(y, 9, 5, sel, [&](int i) { return kStatNm[i]; }, Pal::Green); if (c >= 0) ruleDraft.strArg = kStatId[c]; y += rows(9, 5) * 36.0f + 2; }
        if (a->chips & CH_HAZ) { ui.Text("TIPO DI ZONA", x, y, 12, Pal::Green, true); y += 16; int sel = -1; for (int i = 0; i < 8; i++) if (ruleDraft.strArg == kHazId[i]) sel = i;
            int c = chips(y, 8, 4, sel, [&](int i) { return kHazNm[i]; }, Pal::Orange); if (c >= 0) ruleDraft.strArg = kHazId[c]; y += rows(8, 4) * 36.0f + 2; }
        if (a->chips & CH_POS) { ui.Text("DOVE", x, y, 12, Pal::Green, true); y += 16; int sel = -1; for (int i = 0; i < 4; i++) if (ruleDraft.x == kPos[i].x && ruleDraft.y == kPos[i].y) sel = i;
            int c = chips(y, 4, 4, sel, [&](int i) { return kPos[i].label; }, Pal::Pink); if (c >= 0) { ruleDraft.x = kPos[c].x; ruleDraft.y = kPos[c].y; } y += 38; }
        if (a->chips & CH_TELE) { ui.Text("DOVE", x, y, 12, Pal::Green, true); y += 16; int sel = (ruleDraft.target == "behind") ? 0 : (ruleDraft.x == "0" ? 1 : (ruleDraft.x == "rand(-5,5)" ? 2 : -1)); static const char* nm[3] = { "Dietro al nemico", "Al centro", "A caso" };
            int c = chips(y, 3, 3, sel, [&](int i) { return nm[i]; }, Pal::Pink); if (c == 0) ruleDraft.target = "behind"; else if (c == 1) { ruleDraft.target = "nearest"; ruleDraft.x = "0"; ruleDraft.y = "0"; } else if (c == 2) { ruleDraft.target = "nearest"; ruleDraft.x = "rand(-5,5)"; ruleDraft.y = "rand(-5,5)"; } y += 38; }
        if (a->chips & CH_GRAV) { ui.Text(std::string(a->name) == "SET_VEL" ? "NUOVA DIREZIONE" : "DIREZIONE DELLA SPINTA", x, y, 12, Pal::Green, true); y += 16; int sel = -1; for (int i = 0; i < 4; i++) if (ruleDraft.x == kGrav[i].x && ruleDraft.y == kGrav[i].y) sel = i;
            int c = chips(y, 4, 4, sel, [&](int i) { return kGrav[i].label; }, Pal::Pink); if (c >= 0) { ruleDraft.x = kGrav[c].x; ruleDraft.y = kGrav[c].y; } y += 38; }
        // numeri
        int pm = a->params; float colW = (w - 20) / 2.0f; int k = 0; const std::string an = a->name;
        auto place = [&]() { Rectangle rr = { x + (k % 2) * (colW + 20), y + (k / 2) * 62.0f, colW, 62 }; k++; return rr; };
        if (pm & P_AMT) { const char* lb = an == "TIME_SCALE" ? "TEMPO DEL NEMICO (0 = fermo, 1 = normale)" : (an == "ADD_STAT" ? "VARIAZIONE" : (an == "HEAL" ? "CURA (HP)" : (an == "POISON" ? "DANNO AL SECONDO" : (an == "SPAWN_MINION" ? "VITA DEI CLONI" : (an == "BLACK_HOLE" ? "DANNO AL SECONDO" : (an == "SET_VAR" ? "VALORE" : "DANNO / VALORE"))))));
            if (an == "TIME_SCALE") numRow(811, lb, ruleDraft.amt, 0.0f, 0.0f, 2.0f, 0.1f, false, place()); else if (an == "ADD_STAT") numRow(811, lb, ruleDraft.amt, 20.0f, -500.0f, 1000.0f, 1.0f, true, place()); else numRow(811, lb, ruleDraft.amt, 10.0f, 0.0f, 500.0f, 1.0f, true, place()); }
        if (pm & P_CNT) numRow(812, "QUANTITÀ", ruleDraft.cnt, 1.0f, 1.0f, 36.0f, 1.0f, true, place());
        if (pm & P_DUR) numRow(813, "DURATA (SECONDI)", ruleDraft.dur, 3.0f, 0.1f, 30.0f, 0.2f, false, place());
        if (pm & P_RAD) numRow(814, an == "PROJ" ? "GROSSEZZA" : "RAGGIO", ruleDraft.rad, 2.5f, 0.15f, 15.0f, 0.1f, false, place());
        if (pm & P_SPD) numRow(815, an == "BLACK_HOLE" ? "FORZA DI ATTRAZIONE" : "VELOCITÀ", ruleDraft.spd, 12.0f, -60.0f, 60.0f, 1.0f, true, place());
        if (pm & P_BNC) { float v = (float)ruleDraft.bnc; bool ch = false; v = StatRow(816, an == "WALL_BARRIER" ? "RIFLETTE PROIETTILI (0/1)" : "RIMBALZI SUI MURI", v, 0, an == "WALL_BARRIER" ? 1 : 12, 0, an == "WALL_BARRIER" ? 1 : 12, 1, "%.0f", Pal::Cyan, place(), true, &ch); if (ch) ruleDraft.bnc = (int)v; }
        if (pm & P_WH) { numRow(817, "LARGHEZZA MURO", ruleDraft.w, 3.5f, 0.5f, 12.0f, 0.5f, false, place()); numRow(818, "ALTEZZA MURO", ruleDraft.h, 0.8f, 0.4f, 12.0f, 0.2f, false, place()); }
        if (pm & P_VAR) { float v = (float)ruleDraft.varIdx; bool ch = false; v = StatRow(819, "VARIABILE (v0..v5)", v, 0, 5, 0, 5, 1, "v%.0f", Pal::Gold, place(), true, &ch); if (ch) ruleDraft.varIdx = (int)v; }
        y += ((k + 1) / 2) * 62.0f + 4;
        if (pm & P_ANG) {
            static const char* angN[5] = { "Mira nemico", "A caso", "Destra 0", "Basso 90", "Opposto" };
            static const char* angE[5] = { "angle", "rand(0,2*pi)", "0", "pi*0.5", "angle+pi" };
            int asel = -1; for (int i = 0; i < 5; i++) if (ruleDraft.ang == angE[i]) asel = i;
            int ac = chips(y, 5, 5, asel, [&](int i) { return angN[i]; }, Pal::Purple); if (ac >= 0) ruleDraft.ang = angE[ac]; y += 38;
        }
        if (a->chips & CH_TXT) {
            ui.Text(("Testo mostrato:  \"" + ruleDraft.strArg + "\"").c_str(), x, y + 6, 14, Pal::Text);
            if (ui.Button({ x + w - 180, y, 180, 32 }, "Cambia testo", Pal::PanelHi, Pal::Cyan, 13)) { ruleTextTarget = 4; nativeTarget = 6; OpenNativeInputDialog("Testo sopra la palla", ruleDraft.strArg); }
            y += 38;
        }
        float fx = x; int nf = ((pm & P_HOME) ? 1 : 0) + ((pm & P_PIERCE) ? 1 : 0) + ((pm & P_TRACK) ? 1 : 0) + ((pm & P_IGN) ? 1 : 0); float fw = nf ? (w - (nf - 1) * 8.0f) / nf : 0;
        if (pm & P_HOME) { if (ui.Chip({ fx, y, fw, 32 }, ruleDraft.homing ? "Insegue: SÌ" : "Insegue: NO", Pal::Green, ruleDraft.homing, 12.5f)) ruleDraft.homing = !ruleDraft.homing; fx += fw + 8; }
        if (pm & P_PIERCE) { if (ui.Chip({ fx, y, fw, 32 }, ruleDraft.pierce ? "Trapassa: SÌ" : "Trapassa: NO", Pal::Green, ruleDraft.pierce, 12.5f)) ruleDraft.pierce = !ruleDraft.pierce; fx += fw + 8; }
        if (pm & P_TRACK) { if (ui.Chip({ fx, y, fw, 32 }, ruleDraft.track ? "Segue nemico: SÌ" : "Ruota su sé", Pal::Green, ruleDraft.track, 12.5f)) ruleDraft.track = !ruleDraft.track; fx += fw + 8; }
        if (pm & P_IGN) { if (ui.Chip({ fx, y, fw, 32 }, ruleDraft.ignoreShield ? "Ignora scudo: SÌ" : "Ignora scudo: NO", Pal::Orange, ruleDraft.ignoreShield, 12.5f)) ruleDraft.ignoreShield = !ruleDraft.ignoreShield; }
        if (pm == 0 && !a->chips) ui.Text("Questa azione non ha parametri: scatta e basta.", x, y, 14, Pal::Muted);
    }
    // ---------- barra in basso ----------
    if (ui.Button({ r.x + 24, footY, 170, 48 }, "Annulla", Pal::PanelHi, Pal::Text, 16)) { ruleEdit = false; return; }
    if (rulePage < 2 && ui.Button({ r.x + r.width / 2 - 85, footY, 170, 48 }, "Avanti", Pal::PanelHi, Pal::Cyan, 16)) rulePage++;
    if (ui.Button({ r.x + r.width - 24 - 240, footY, 240, 48 }, "SALVA ABILITÀ", Pal::Green, { 6, 30, 18, 255 }, 17)) {
        if (ruleIdx >= 0 && ruleIdx < (int)editDraft.scriptRules.size()) editDraft.scriptRules[ruleIdx] = ruleDraft; else if (editDraft.scriptRules.size() < 12) editDraft.scriptRules.push_back(ruleDraft);
        ruleEdit = false; SetToast("Abilità salvata nella palla (ricorda di premere SALVA)"); SND(SFX_WIN);
    }
}

// ============================================================================
//  Editor Codice / Python + Guida Sintassi (creazione manuale avanzata)
// ============================================================================
void PallaGame::CodeModal() {
    ui.enabled = true;
    DrawRectangle(0, 0, (int)std::ceil(W), (int)std::ceil(H), { 3, 5, 12, 200 });
    Rectangle r = { W * 0.5f - 360, std::max(10.0f, H * 0.5f - 255), 720, std::min(510.0f, H - 20.0f) };
    ui.Panel(r, 22, { 16, 23, 42, 255 }, A(Pal::Cyan, 0.75f), 1.8f);
    ui.Text("Codice Abilità (Python o RULE:)", r.x + 24, r.y + 16, 22, Pal::Text, true);
    if (ui.Chip({ r.x + r.width - 210, r.y + 14, 186, 30 }, codePython ? "Vista: Python semplice" : "Vista: RULE:", Pal::Purple, true, 12.5f)) {
        ParsedBallScript ps = ParseAIScript(codeBuf);
        codePython = !codePython;
        if (codePython) {
            char hdr[240];
            std::snprintf(hdr, sizeof(hdr), "nome = \"%s\"\nhp = %d\ndanno = %d\nvelocita = %.2f\ntaglia = %.2f\ncolore = (%d,%d,%d)\nstile = \"%s\"\ncontatto = %d\n",
                editDraft.name.c_str(), editDraft.hp, editDraft.dmg, editDraft.speedMult, editDraft.baseRadius,
                (int)editDraft.color.r, (int)editDraft.color.g, (int)editDraft.color.b, editDraft.visualStyle.c_str(), editDraft.contactMode);
            codeBuf = std::string(hdr) + RulesToPython(ps.rules.empty() ? editDraft.scriptRules : ps.rules);
        } else {
            BallDef tmp = editDraft; if (!ps.rules.empty()) tmp.scriptRules = ps.rules;
            codeBuf = ScriptText(tmp);
        }
    }
    Rectangle box = { r.x + 24, r.y + 56, r.width - 48, r.height - 180 };
    ui.Panel(box, 12, { 10, 15, 28, 255 }, Pal::Border, 1.3f, false);
    ui.ScissorBegin({ box.x + 4, box.y + 4, box.width - 8, box.height - 8 });
    if (codeBuf.empty()) ui.Text("Scrivi o incolla qui le regole (es. ogni(2.0): laser(danno=10, rimbalzi=2))", box.x + 12, box.y + 12, 13.5f, Pal::Dim);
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
    if (ui.Button({ r.x + 310, ty, 140, 36 }, "Guida sintassi", Pal::PanelHi, Pal::Gold, 14)) syntaxOpen = true;
#ifdef __ANDROID__
    if (ui.Button({ r.x + 458, ty, 140, 36 }, "Tastiera", Pal::Blue, WHITE, 14)) { nativeTarget = 5; OpenNativeInputDialog("Codice palla", codeBuf); }
#endif
    float fy = r.y + r.height - 58;
    if (ui.Button({ r.x + 24, fy, 150, 44 }, "Chiudi", Pal::PanelHi, Pal::Text, 16)) codeOpen = false;
    if (ui.Button({ r.x + r.width - 264, fy, 240, 44 }, "APPLICA ALLA PALLA", Pal::Green, { 6, 30, 18, 255 }, 16)) {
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
            editDraft.power = 1.0f;
            editDraft.scriptRules = ps.rules; codeOpen = false; codeErr.clear();
            SetToast(ps.warnings.empty() ? "Codice applicato alla palla!" : "Applicato (" + std::to_string(ps.warnings.size()) + " righe ignorate)"); SND(SFX_WIN);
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
        "Puoi creare palle scrivendo righe semplici (incollandole in 'Importa palla' o in 'Codice / Python'):\n\n"
        "Statistiche opzionali (se importi una palla intera):\n"
        "  nome = \"Tempesta\"   rarita = \"ULTRA\"   hp = 160   dmg = 8   velocita = 1.2\n"
        "  colore = (120, 80, 255)   stile = \"orbit\"   scudo = 60   regen = 3\n\n"
        "Trigger (quando scatta):  ogni(2.0):   sul_muro():   al_colpo():   se_colpita():\n"
        "  all_inizio():   se_uccide():   quando(\"hppct < 40\", una_volta=1):\n\n"
        "Azioni speciali:\n"
        "  proiettili(danno=8, quantita=3, velocita=14, rimbalzi=2, insegue=1)\n"
        "  laser(danno=10, quantita=2, rimbalzi=3)   |   raggio_ultra(danno=4, durata=2.5)\n"
        "  buco_nero(x=\"ex\", y=\"ey\", danno=4, durata=3, raggio=3, forza=12)\n"
        "  ferma_tempo(durata=2)   |   muro(x=\"0\", y=\"0\", larghezza=4, altezza=0.8, durata=3)\n"
        "  gravita(x=\"0\", y=\"10\", durata=2.5)   |   teletrasporto(bersaglio=\"behind\")\n"
        "  esplosione(danno=15, raggio=3)   |   cloni(quantita=2, danno=28)   |   ruba_abilita()";
    ui.Wrap(doc, r.x + 24, r.y + 56, r.width - 48, 13.5f, Pal::Text, true);
    if (ui.Button({ r.x + r.width - 184, r.y + r.height - 58, 160, 44 }, "Chiudi", Pal::PanelHi, Pal::Text, 16)) syntaxOpen = false;
}

// ============================================================================
//  Bluetooth PvP (Modal + Sincronizzazione Host-Client)
// ============================================================================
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
            if (std::sscanf(line.c_str() + 6, "%d:%d:%63s", &md, &mut, eid) >= 2) {
                mode = (GameMode)md; roundMut = mut; PrepareNextRound();
            }
        } else if (line == "LAUNCH" && !btIsHost && state == GameState::AIM) { LaunchRound(); }
        else if (line.rfind("BALL:", 0) == 0) {
            std::string id = line.substr(5);
            if (btIsHost) { btClientBallId = id; btClientReady = true; if (btHostReady && selectedPrimary) { p2Ball = FindBallById(id); BeginAimPhase(); } }
            else { btClientBallId = id; btHostReady = true; if (btClientReady && selectedPrimary) { p2Ball = FindBallById(id); BeginAimPhase(); } }
        } else if (line.rfind("IN:", 0) == 0 && btIsHost && state == GameState::ARENA && activeMatch.fighters.size() > 1) {
            float mx = 0, my = 0, ang = 0; int fr = 0;
            if (std::sscanf(line.c_str() + 3, "%f:%f:%f:%d", &mx, &my, &ang, &fr) == 4) {
                activeMatch.BrawlControl(1, { mx, my }, ang, fr != 0, &audio, soundOn);
            }
        } else if (line.rfind("S:", 0) == 0 && !btIsHost && state == GameState::ARENA && activeMatch.fighters.size() >= 2) {
            float tm = 0, x0 = 0, y0 = 0, l0 = 0, x1 = 0, y1 = 0, l1 = 0; int en = 0, wn = -1, h0 = 100, h1 = 100;
            if (std::sscanf(line.c_str() + 2, "%f:%d:%d:%f:%f:%d:%f:%f:%f:%d:%f",
                &tm, &en, &wn, &x0, &y0, &h0, &l0, &x1, &y1, &h1, &l1) >= 11) {
                activeMatch.time = tm;
                activeMatch.fighters[0].pos = { x0, y0 }; activeMatch.fighters[0].hp = h0; activeMatch.fighters[0].look = l0;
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
        ui.Wrap("Il multiplayer Bluetooth classico (RFCOMM) è attivo nella build Android tra 2 telefoni (es. due Galaxy).\nSu Windows usa il pulsante '2 GIOCATORI' nella Lobby per giocare in 2 sullo stesso PC!", r.x + 24, r.y + 70, r.width - 48, 16, Pal::Muted);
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
    if (btPaired.empty()) ui.Wrap("Associa prima i due telefoni nelle Impostazioni Bluetooth di Android, poi tocca 'Aggiorna Associati' e scegli l'altro telefono per connetterti (oppure uno fa 'Ospita' e l'altro si connette).", list.x + 14, list.y + 14, list.width - 28, 14, Pal::Dim);
    for (size_t i = 0; i < btPaired.size() && i < 4; i++) {
        Rectangle dr = { list.x + 10, list.y + 10 + i * 48.0f, list.width - 20, 42 };
        if (ui.Button(dr, ("Connetti a: " + btPaired[i].first + " (" + btPaired[i].second + ")").c_str(), Pal::PanelHi, Pal::Cyan, 14)) { btIsHost = false; NativeBtConnect(btPaired[i].second); }
    }

    float fy = r.y + r.height - 64;
    if (conn) {
        if (ui.Chip({ r.x + 24, fy - 46, 190, 34 }, mode == GameMode::MODE_BRAWL ? "Modo: Brawl Arena" : "Modo: 1v1 Classico", Pal::Purple, true, 14)) {
            mode = (mode == GameMode::MODE_BRAWL) ? GameMode::MODE_1V1 : GameMode::MODE_BRAWL;
        }
        if (btIsHost && ui.Button({ r.x + 226, fy - 46, r.width - 250, 34 }, "AVVIA PARTITA BLUETOOTH!", Pal::Green, { 6, 30, 18, 255 }, 15)) {
            btActive = true; btOpen = false; twoPlayer = false; StartNewMatch(); return;
        }
        if (!btIsHost) { btActive = true; ui.Text("Connesso! Attendi che l'Host avvii la partita...", r.x + 226, fy - 38, 14, Pal::Green, true); }
    }
    if (ui.Button({ r.x + 24, fy, 170, 46 }, "Disconnetti", { 120, 32, 48, 255 }, WHITE, 15)) { NativeBtDisconnect(); btActive = false; }
    if (ui.Button({ r.x + r.width - 184, fy, 160, 46 }, "Chiudi", Pal::PanelHi, Pal::Text, 16)) btOpen = false;
}

static std::string NewCustomId();

static void ApplyDraftTo(BallDef& dst, const BallDef& src) {
    if (!src.name.empty()) dst.name = src.name;
    dst.rarity = src.rarity; dst.color = src.color; dst.accentColor = src.accentColor;
    dst.pattern = src.pattern; dst.trailStyle = src.trailStyle; dst.contactMode = src.contactMode;
    dst.hp = ClampI(src.hp, 50, 2000); dst.dmg = ClampI(src.dmg, 0, 500);
    dst.speedMult = ClampF(src.speedMult, 0.2f, 5.0f); dst.baseRadius = ClampF(src.baseRadius, 0.3f, 3.5f);
    dst.power = ClampF(src.power, 0.2f, 5.0f); dst.regen = ClampF(src.regen, 0.0f, 200.0f); dst.shield = ClampI(src.shield, 0, 5000); dst.reflect = ClampI(src.reflect, 0, 500); dst.lifesteal = ClampF(src.lifesteal, 0.0f, 200.0f);
    dst.visualStyle = src.visualStyle.empty() ? "none" : src.visualStyle; dst.desc = src.desc; dst.scriptRules = src.scriptRules;
    if (dst.isCustom) dst.customPrompt = ScriptText(dst);
}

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

    if (editBuiltin && editTarget && editedIds.count(editTarget->id) && ui.Button({ lx, by, lw, 46 }, "Ripristina originale", { 90, 40, 30, 255 }, Pal::Text, 15)) { ResetEdit(); return; }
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

static std::string NewCustomId() {
    static int counter = 0; counter++;
    return "custom_" + std::to_string((long long)std::time(nullptr)) + "_" + std::to_string(counter) + "_" + std::to_string((int)GetBallCatalog().size());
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
    if (ui.Button({ r.x + 310, ty, 140, 36 }, "Guida sintassi", Pal::PanelHi, Pal::Gold, 14)) syntaxOpen = true;
#ifdef __ANDROID__
    if (ui.Button({ r.x + 458, ty, 140, 36 }, "Tastiera", Pal::Blue, WHITE, 14)) { nativeTarget = 5; OpenNativeInputDialog("Codice palla", codeBuf); }
#endif
    float fy = r.y + r.height - 58;
    if (ui.Button({ r.x + 24, fy, 150, 44 }, "Chiudi", Pal::PanelHi, Pal::Text, 16)) codeOpen = false;
    if (ui.Button({ r.x + r.width - 264, fy, 240, 44 }, "APPLICA ALLA PALLA", Pal::Green, { 6, 30, 18, 255 }, 16)) {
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
        ui.Wrap("Il multiplayer Bluetooth classico (RFCOMM) è attivo nella build Android tra 2 telefoni.\nSu Windows usa '2 GIOCATORI' nella Lobby!", r.x + 24, r.y + 70, r.width - 48, 16, Pal::Muted);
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