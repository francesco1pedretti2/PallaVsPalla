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

static Rarity SuggestRarity(float wr) {
    static const float cut[5] = { 0.425f, 0.475f, 0.525f, 0.575f, 0.625f }; int r = 0; while (r < 5 && wr >= cut[r]) r++; return (Rarity)r;
}
static char TierLetter(float wr) { return wr >= 0.65f ? 'S' : (wr >= 0.57f ? 'A' : (wr >= 0.50f ? 'B' : (wr >= 0.43f ? 'C' : 'D'))); }
static Color TierColor(char t) { switch (t) { case 'S': return Pal::Gold; case 'A': return Pal::Green; case 'B': return Pal::Cyan; case 'C': return Pal::Orange; default: return Pal::Red; } }

static const char* kMutName[8] = { "Nessuno", "Lento", "Giganti", "Ostacoli", "Danno x2", "Vita 1/2", "Veloce", "Caos" };
static const char* kMutTip[8] = { "Partita normale", "Il tempo scorre al 60%", "Tutte le palle giganti", "Pilastri nell'arena", "Danno raddoppiato", "Metà vita", "Velocità 1.5x", "Mutatore casuale a round" };

static std::mutex g_diagMx; static std::string g_diagText; static std::atomic<bool> g_diagBusy{false};
static void StartDiag() {
    if (g_diagBusy.exchange(true)) return; { std::lock_guard<std::mutex> lk(g_diagMx); g_diagText.clear(); }
    std::thread([]() { std::string r; try { r = NativeNetDiagnose(); } catch (...) { r = "Errore interno nel test."; } { std::lock_guard<std::mutex> lk(g_diagMx); g_diagText = r; } g_diagBusy.store(false); }).detach();
}
static float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
static Color A(Color c, float a) { return Fade2(c, a); }
static int ClampI(int v, int a, int b) { return v < a ? a : (v > b ? b : v); }
static float ClampF(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }

void PallaGame::LoadKey() {
    std::ifstream f(keyFile); std::string l1, l2, l3; if (f.is_open()) { std::getline(f, l1); std::getline(f, l2); std::getline(f, l3); }
    geminiApiKey = SanitizeApiKey(l1);
    while (!l2.empty() && (l2.back() == '\r' || l2.back() == ' ')) l2.pop_back();
    if (!l3.empty()) aiMode = std::max(0, std::min(3, std::atoi(l3.c_str())));
    AiSetMode(aiMode); if (!l2.empty() && l2.find(' ') == std::string::npos) { AiSetModel(l2); savedModel = l2; }
}
void PallaGame::WriteKey() const { std::ofstream f(keyFile); if (f.is_open()) f << geminiApiKey << "\n" << AiGetModel() << "\n" << aiMode << "\n"; }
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
void PallaGame::ApplySettings() { SetMasterVolume(opt.volume); SetTargetFPS(opt.fps); SetArenaTheme(opt.theme); NativeSetRefreshRate((float)opt.fps); }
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
void PallaGame::LoadSave() { std::ifstream f(saveFile); if (!f.is_open()) return; std::string l; if (std::getline(f, l)) { std::istringstream iss(l); iss >> save.wins >> save.streak >> save.rp >> save.level >> save.xp >> save.bestWave; } if (save.level < 1) save.level = 1; }
void PallaGame::WriteSave() const { std::ofstream f(saveFile); if (!f.is_open()) return; f << save.wins << " " << save.streak << " " << save.rp << " " << save.level << " " << save.xp << " " << save.bestWave << "\n"; }
void PallaGame::SetToast(const std::string& msg) { toastMsg = msg; toastTimer = 3.0f; }

static std::string ScriptText(const BallDef& d) {
    char b[240]; std::string t;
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
    std::string ab; if (iss >> ab && ab != "-") b.abilityId = ab;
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
        if (b.desc.empty()) b.desc = "Palla creata da te (" + std::to_string(b.scriptRules.size()) + " regole)";
        GetBallCatalog().push_back(b);
    }
}
void PallaGame::WriteCustomBalls() const {
    std::ofstream f(customFile); if (!f.is_open()) return;
    std::vector<const BallDef*> cs; for (const auto& b : GetBallCatalog()) if (b.isCustom && !b.deleted) cs.push_back(&b);
    f << cs.size() << "\n"; for (const auto* b : cs) WriteBallBlock(f, *b);
}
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

void PallaGame::Init(const std::string& dataDir) {
    LocalLlmSetDataDir(dataDir);
    saveFile = dataDir + "palla_vs_palla_save.txt"; customFile = dataDir + "palla_vs_palla_custom.txt"; keyFile = dataDir + "palla_gemini_key.txt"; editsFile = dataDir + "palla_vs_palla_edits.txt"; settingsFile = dataDir + "palla_vs_palla_settings.txt"; statsFile = dataDir + "palla_vs_palla_stats.txt";
    audio = Audio_Init(); ui.Init(); GfxInit();
    previewTex = LoadRenderTexture(640, 480); SetTextureFilter(previewTex.texture, TEXTURE_FILTER_BILINEAR);
    trainDummy.id = "__dummy"; trainDummy.name = "Sacco 1000 HP"; trainDummy.isDummy = true; trainDummy.frozen = true; trainDummy.hp = 1000; trainDummy.dmg = 0; trainDummy.speedMult = 0.0f;
    trainDummy.baseRadius = 1.4f; trainDummy.color = { 148, 163, 184, 255 }; trainDummy.rarity = Rarity::Raro; trainDummy.visualStyle = "none"; trainDummy.desc = "Bersaglio prova.";
    { ParsedBallScript ps = ParseAIScript("NAME: Titano\nHP: 900\nDMG: 16\nSPEED: 0.8\nSIZE: 1.9\nRARITY: ULTRA\nCOLOR: 190,40,70\nSTYLE: none\nSHIELD: 150\nREGEN: 2\n"
          "RULE: trig=EVERY act=SHOCKWAVE int=\"6\" rad=\"4\" amt=\"16\"\nRULE: trig=EVERY act=PROJ int=\"2.4\" cnt=\"9\" ang=\"angle\" spd=\"9\" amt=\"7\" rad=\"0.3\"\n"
          "RULE: trig=EVERY act=PROJ int=\"3.6\" cnt=\"9\" ang=\"angle+1.5\" spd=\"8\" amt=\"7\" rad=\"0.3\"\nRULE: trig=EVERY act=SPAWN_MINION int=\"14\" cnt=\"2\" amt=\"35\"\n"
          "RULE: trig=WHEN act=ADD_STAT cond=\"hppct<50\" str=\"speed\" amt=\"0.25\" once=\"1\"\nRULE: trig=WHEN act=BLACK_HOLE cond=\"hppct<30\" x=\"ex\" y=\"ey\" dur=\"4\" rad=\"3\" amt=\"5\" spd=\"14\" once=\"1\"\n");
      bossDef.id = "__boss"; bossDef.name = "Titano"; bossDef.hp = ps.hp; bossDef.dmg = ps.dmg; bossDef.speedMult = ps.speed; bossDef.baseRadius = ps.size; bossDef.rarity = ps.rarity; bossDef.color = ps.color;
      bossDef.visualStyle = ps.style; bossDef.shield = ps.shield; bossDef.regen = ps.regen; bossDef.scriptRules = ps.rules; bossDef.desc = "Il boss: onde d'urto, raffiche e cloni."; }
    for (const auto& b : GetBallCatalog()) originals[b.id] = b;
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
    if (mode == GameMode::MODE_SURVIVAL) {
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
    if (twoPlayer) { resultInfo = { won, 0, 0, false, activeMatch.time }; SND(SFX_WIN); if (opt.vibration) NativeVibrate(90); state = GameState::RESULT; return; }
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
void PallaGame::OpenAiChatStudio() {
    if (!aiEditMode && (AiBusyHere() || aiUnseen)) { aiUnseen = false; state = GameState::AI_CHAT; SND(SFX_CLICK); return; }
    draftCustom = BallDef{}; draftCustom.name = "Nuova Palla"; draftCustom.rarity = Rarity::Epico; draftCustom.color = { 34, 211, 238, 255 };
    draftCustom.hp = 100; draftCustom.dmg = 8; draftCustom.speedMult = 1.0f; draftCustom.baseRadius = 1.15f; draftCustom.visualStyle = "none"; draftCustom.isCustom = true;
    chatHistory.clear();
    ChatTurn g; g.isUser = false; g.text = "Ciao! Descrivimi qualsiasi palla (buchi neri, meteore, fulmini, ferma tempo...). Usa 'Modo: Locale 0ms' per crearla subito offline o Gemini!";
    chatHistory.push_back(g); chatInput.clear(); chatStick = true; nativeTarget = 0; aiEditMode = false; aiJobId++; aiRetried = false; liveActive = false; if (aiBusy.load()) AiCancel(); Warmup();
    state = GameState::AI_CHAT; SND(SFX_CLICK);
    if (geminiApiKey.empty() && aiMode < 2) { keyModal = true; modalKey.clear(); modalError.clear(); modalOffer = false; }
}

void PallaGame::StartAiJob(AiJob kind, const std::string& hiddenTurn) {
    if (aiBusy.load()) return;
    if (aiThread.joinable()) aiThread.join();
    aiBusy.store(true); aiBusyTime = 0.0f; liveActive = false; liveChat.clear(); liveSeen.clear(); liveDraft = draftCustom; liveTimer = 0.0f;
    unsigned sid = aiJobId; aiRunSid.store(sid); aiRunKind.store((int)kind);
    AiBeginRequest();
    std::string key = (kind == AiJob::VERIFY) ? modalKey : geminiApiKey, cur = draftCustom.customPrompt;
    std::vector<ChatTurn> hist = chatHistory;
    if (!hiddenTurn.empty()) { ChatTurn h; h.isUser = true; h.text = hiddenTurn; hist.push_back(h); }
    if (kind == AiJob::CHAT) NativeAiJobStarted();
    aiThread = std::thread([this, kind, key, hist, cur, sid]() {
        AiResult r;
        try { r = (kind == AiJob::VERIFY) ? GeminiCheckKey(key) : GeminiGenerate(key, hist, cur); }
        catch (...) { r.ok = false; r.error = "Errore interno del client AI."; }
        if (kind == AiJob::CHAT) {
            std::string title, text;
            if (!r.cancelled) {
                if (r.ok) { ParsedBallScript ps = ParseAIScript(r.text); if (ps.ok) { title = "Palla pronta: " + (ps.name.empty() ? std::string("nuova palla") : ps.name); text = "Tocca per aprire Palla VS Palla"; } }
                else { title = "AI: errore"; text = r.error.substr(0, 110); }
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
        if (state != GameState::AI_CHAT) { aiUnseen = true; SetToast("AI: " + r.error.substr(0, 90)); }
        if (r.keyProblem) { keyModal = true; modalKey = geminiApiKey; modalError.clear(); modalOffer = false; }
        return;
    }
    ParsedBallScript ps = ParseAIScript(r.text);
    if (!ps.ok) {
        if (!aiRetried && aiMode < 2) {
            aiRetried = true; SetToast("Risposta non valida, riprovo...");
            StartAiJob(AiJob::CHAT, "Riscrivi la palla SOLO con le righe CHAT, NAME, RARITY, HP, DMG, SPEED, SIZE, COLOR, STYLE e RULE, senza altro testo."); return;
        }
        ChatTurn e; e.isUser = false; e.isError = true; e.text = "Formato non riconosciuto: prova 'Modo: Locale 0ms' o riformula.";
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
    if (!ps.warnings.empty()) { say += "  [Attenzione: " + std::to_string(ps.warnings.size()) + " regola/e ignorata/e.]"; }
    ChatTurn m; m.isUser = false; m.text = r.text; m.shown = say; chatHistory.push_back(m); chatStick = true; SND(SFX_WIN);
    if (state != GameState::AI_CHAT) { aiUnseen = true; SetToast("Palla pronta: " + draftCustom.name); }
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

void PallaGame::AppendTyped(std::string& t, size_t maxLen, bool singleLine) {
    const InputState& in = ui.in;
    for (int i = 0; i < in.backspaces && !t.empty(); i++) { size_t k = t.size() - 1; while (k > 0 && ((unsigned char)t[k] & 0xC0) == 0x80) k--; t.erase(k); }
    auto add = [&](const std::string& s) { for (char c : s) { if ((unsigned char)c < 32 && c != '\n') { if (c == '\t') t.push_back(' '); continue; } if (c == '\n' && singleLine) { t.push_back(' '); continue; } if (t.size() < maxLen) t.push_back(c); } };
    if (!in.typed.empty()) add(in.typed);
    if (in.ctrlV) { std::string cl = ClipGet(); if (!cl.empty()) add(cl); }
    while (!t.empty()) { size_t k = t.size() - 1; while (k > 0 && ((unsigned char)t[k] & 0xC0) == 0x80) k--; unsigned char c = (unsigned char)t[k]; size_t need = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1; if (t.size() - k < need) t.erase(k); else break; }
}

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
    if (delConfirm > 0.0f) delConfirm -= dt;
    if ((state == GameState::DRAFT || state == GameState::ALL_PICK) && draftWaitTimer > 0.0f) draftWaitTimer = std::max(0.0f, draftWaitTimer - dt);
    if (rateFinished.exchange(false)) {
        if (rateThread.joinable()) rateThread.join();
        std::lock_guard<std::mutex> lk(rateMx);
        if (rateOk.load()) {
            if (rateKind.load() == 1) { rateHave = !rateResults.empty(); if (rateHave) SetToast("Classifica pronta!"); }
            else if (!rateResults.empty()) { editWinrate = rateResults[0].winrate; editRated = true; }
        }
    }
    if (rateRunning.load() && state != GameState::TIER && state != GameState::EDIT) rateCancel.store(true);
    if (aiBusy.load()) aiBusyTime += dt;
    AiResult r; AiJob k = AiJob::NONE; bool got = false; unsigned sid = 0;
    { std::lock_guard<std::mutex> lk(aiMutex); if (aiReplyReady) { aiReplyReady = false; r = aiResult; k = aiJobKind; sid = aiResultSid; got = true; } }
    if (got && (k == AiJob::VERIFY || sid == aiJobId)) HandleAiResult(r, k);
    if (aiBusy.load() && AiBusyHere() && aiRunKind.load() != (int)AiJob::VERIFY && !keyModal) { liveTimer -= dt; if (liveTimer <= 0.0f) { liveTimer = 0.07f; ApplyLiveText(AiStreamPartial()); } }

    if (in.nativeTextReady) {
        if (nativeTarget == 1) { chatInput = in.nativeText; SendAiChatMessage(); }
        else if (nativeTarget == 2) { modalKey = in.nativeText; modalError.clear(); }
        else if (nativeTarget == 3) { editDraft.name = in.nativeText.substr(0, 40); }
        else if (nativeTarget == 4) { editDraft.desc = in.nativeText.substr(0, 200); }
        else if (nativeTarget == 5) { codeBuf = in.nativeText; codeErr.clear(); }
        else if (nativeTarget == 7) { collSearch = in.nativeText.substr(0, 40); collScroll = 0; }
        else if (nativeTarget == 6) {
            std::string val = in.nativeText;
            if (ruleTextTarget == 1) ruleDraft.cond = val; else if (ruleTextTarget == 2) ruleDraft.amt = val;
            else if (ruleTextTarget == 3) ruleDraft.interval = val; else if (ruleTextTarget == 4) ruleDraft.strArg = val;
            else if (ruleTextTarget == 5) ruleDraft.ang = val; else if (ruleTextTarget == 6) ruleDraft.cnt = val;
            else if (ruleTextTarget == 7) ruleDraft.dur = val; else if (ruleTextTarget == 8) ruleDraft.rad = val;
            else if (ruleTextTarget == 9) ruleDraft.spd = val; else if (ruleTextTarget == 10) ruleDraft.x = val;
            else if (ruleTextTarget == 11) ruleDraft.y = val; else if (ruleTextTarget == 12) ruleDraft.w = val;
            else if (ruleTextTarget == 13) ruleDraft.h = val;
            ruleTextTarget = 0;
        }
        nativeTarget = 0;
    }
    if (keyModal) { AppendTyped(modalKey, 220, true); if (in.enter && !aiBusy.load() && !modalKey.empty()) { modalError.clear(); StartAiJob(AiJob::VERIFY); } }
    else if (codeOpen) { AppendTyped(codeBuf, 8000, false); }
    else if (ruleEdit && ruleTextTarget > 0) {
        std::string* tg = &ruleDraft.cond;
        if (ruleTextTarget == 2) tg = &ruleDraft.amt; else if (ruleTextTarget == 3) tg = &ruleDraft.interval;
        else if (ruleTextTarget == 4) tg = &ruleDraft.strArg; else if (ruleTextTarget == 5) tg = &ruleDraft.ang;
        else if (ruleTextTarget == 6) tg = &ruleDraft.cnt; else if (ruleTextTarget == 7) tg = &ruleDraft.dur;
        else if (ruleTextTarget == 8) tg = &ruleDraft.rad; else if (ruleTextTarget == 9) tg = &ruleDraft.spd;
        else if (ruleTextTarget == 10) tg = &ruleDraft.x; else if (ruleTextTarget == 11) tg = &ruleDraft.y;
        else if (ruleTextTarget == 12) tg = &ruleDraft.w; else if (ruleTextTarget == 13) tg = &ruleDraft.h;
        AppendTyped(*tg, 80, true); if (in.enter) ruleTextTarget = 0;
    }
    else if ((state == GameState::COLLECTION || state == GameState::DRAFT || state == GameState::ALL_PICK) && collFocus == 1) { AppendTyped(collSearch, 40, true); if (in.enter) collFocus = 0; }
    else if (state == GameState::AI_CHAT) { AppendTyped(chatInput, 400, true); if (in.enter) SendAiChatMessage(); }
    else if (state == GameState::EDIT && editFocus != 0) {
        if (editFocus == 1) AppendTyped(editDraft.name, 26, true); else AppendTyped(editDraft.desc, 160, true);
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
    if (state == GameState::RPS && rpsPlayer >= 0) { if (in.pressed) rpsShowTimer = 0.0f; rpsShowTimer -= dt; if (rpsShowTimer <= 0.0f) state = GameState::DRAFT; return; }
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
        if (training && !trainSettings) {
            auto& cv = trainCurve[std::max(0, std::min(2, trainRound - 1))];
            while (activeMatch.time >= (float)(cv.size() + 1) * 0.5f && cv.size() < 400) { float d = 0; for (const auto& f : activeMatch.fighters) if (f.team == 1 && !f.isMinion) { d = (float)std::max(0, trainOppMax - std::max(0, f.hp)); break; } cv.push_back(d); }
        }
        if (training && !trainSettings && !activeMatch.ended && activeMatch.time >= 60.0f) { activeMatch.ended = true; activeMatch.winnerTeam = -1; }
        if (activeMatch.ended) {
            if (opt.killcam && !killCamPlayed && activeMatch.winnerTeam >= 0) {
                killCamPlayed = true; killCam = 1.1f; killPos = { 0, 0 };
                for (const auto& f : activeMatch.fighters) if (f.hp <= 0 && f.team != activeMatch.winnerTeam) { killPos = f.pos; break; }
                if (opt.vibration) NativeVibrate(70);
            }
            if (killCam > 0.0f) { killCam -= dt; activeMatch.UpdateFx(dt * 0.3f); if (killCam <= 0.0f) { killCam = 0; killCamPlayed = false; OnRoundEnded(); } }
            else { killCamPlayed = false; OnRoundEnded(); }
        }
    }
}

void PallaGame::Frame(float dt, const InputState& in, float virtW, float uiScale) {
    W = virtW; H = (float)GetScreenHeight() / uiScale; ui.Begin(in, virtW, uiScale); ui.H = H; globalTime += dt; frameDt = dt;
    curCam = MakeArenaCamera((state == GameState::ARENA || state == GameState::ROUND_END) ? activeMatch.shake : 0.0f);
    if (killCam > 0.0f && state == GameState::ARENA) {
        float u = 1.0f - killCam / 1.1f, e = sinf(std::min(1.0f, u * 2.0f) * 1.5708f);
        curCam.position = { killPos.x * 0.45f * e, 23.0f - 8.0f * e, killPos.y * 0.45f * e + 0.01f }; curCam.target = { killPos.x * 0.5f * e, 0.0f, killPos.y * 0.5f * e };
    }
    Logic(dt);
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

void PallaGame::ScreenDraft() {
    char hdr[96];
    if (btActive) std::snprintf(hdr, sizeof(hdr), "BLUETOOTH PvP  -  SCEGLI LA TUA PALLA");
    else if (twoPlayer) std::snprintf(hdr, sizeof(hdr), "2 GIOCATORI  -  TOCCA AL GIOCATORE %d", pickingP2 ? 2 : 1);
    else if (mode == GameMode::MODE_FUSION) std::snprintf(hdr, sizeof(hdr), "ROUND %d  -  SCEGLI %s (FUSIONE)", roundNum, pickingSecondFusion ? "LA 2ª PALLA" : "LA 1ª PALLA");
    else std::snprintf(hdr, sizeof(hdr), "ROUND %d  -  SCEGLI LA TUA PALLA", roundNum);
    Hud();
    ui.TextC(hdr, W * 0.5f, 76, 24, Pal::Text, true);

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