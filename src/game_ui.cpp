#include "game.hpp"
#include "local_llm.hpp"
#include "py_vm.hpp"
#include "render.hpp"
#include "ui_helpers.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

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

static void WriteBallBlock(std::ostream& f, const BallDef& b) {
    f << b.id << " " << (int)b.rarity << " " << (int)b.color.r << " " << (int)b.color.g << " " << (int)b.color.b
      << " " << b.hp << " " << b.dmg << " " << b.speedMult << " " << b.baseRadius << " " << (b.visualStyle.empty() ? "none" : b.visualStyle) << " " << b.scriptRules.size() << " " << (b.abilityId.empty() ? "-" : b.abilityId) << " " << b.regen << " " << b.shield << " " << b.reflect << " " << b.lifesteal << " " << b.power
      << " " << (int)b.accentColor.r << " " << (int)b.accentColor.g << " " << (int)b.accentColor.b << " " << b.pattern << " " << b.trailStyle << " " << b.contactMode << "\n";
    std::string nm = b.name; for (char& c : nm) if (c == '\n' || c == '\r') c = ' ';
    std::string enc; { std::istringstream is(b.customPrompt); std::string l; while (std::getline(is, l)) { while (!l.empty() && l.back() == '\r') l.pop_back(); enc += l + "\x01"; } }
    std::string pyEnc; for (char c : b.pyCode) { if (c == '\n') pyEnc.push_back('\x02'); else if (c != '\r') pyEnc.push_back(c); }`n    if (!pyEnc.empty()) pyEnc = "#PY#" + pyEnc;`n    f << nm << "\n" << enc << "\n" << SerializeScriptRules(b.scriptRules) << (pyEnc.empty() ? "" : pyEnc + "\n");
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
    b.scriptRules = DeserializeScriptRules(block);`n    if (f.peek() == '#') { std::string pyL; std::getline(f, pyL); if (pyL.rfind("#PY#", 0) == 0) { b.pyCode = pyL.substr(4); for (char& c : b.pyCode) if (c == '\x02') c = '\n'; } }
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
            b.visualStyle = e.visualStyle; b.scriptRules = e.scriptRules; b.pyCode = e.pyCode; b.regen = e.regen; b.shield = e.shield; b.reflect = e.reflect; b.lifesteal = e.lifesteal; b.power = e.power; if (!e.desc.empty()) b.desc = e.desc; editedIds.insert(b.id);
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
    StopRate(); AiCancel(); if (aiThread.joinable()) aiThread.join(); LocalLlmShutdown(); PyVmShutdown();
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
void PallaGame::StartSurvivalWave() { MakeWaveEnemies(); roundMut = (mutator == 7) ? 1 + rand() % 6 : mutator; BeginAimPhase(); LaunchRound(); }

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
        if (r.keyProblem) { keyModal = true; modalKey = geminiApiKey; modalError = r.error; modalOffer = false; }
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
    BallDef b = draftCustom; b.isCustom = true; b.id = NewCustomId();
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
            if (joyActive) { Vector2 d = { in.pos.x - joyCenter.x, in.pos.y - joyCenter.y }; float l = std::hypot(d.x, d.y); if (l > 8.0f) mv = { d.x / std::max(45.0f, l), d.y / std::max(45.0f, l) }; }
            bool fire = IsKeyDown(KEY_SPACE) || IsKeyDown(KEY_F) || (in.down && ui.Inside(atkBtn, in.pressPos));
            Vector3 bp = { activeMatch.fighters[0].pos.x, activeMatch.fighters[0].r, activeMatch.fighters[0].pos.y };
            Vector2 sp = GetWorldToScreen(bp, curCam); sp.x /= ui.scale; sp.y /= ui.scale;
            if (in.pos.x > 0 && !joyActive && !ui.Inside(atkBtn, in.pos) && std::hypot(in.pos.x - sp.x, in.pos.y - sp.y) > 12.0f) brawlAimAng = atan2f(in.pos.y - sp.y, in.pos.x - sp.x);
            else if (std::hypot(mv.x, mv.y) > 0.1f) brawlAimAng = atan2f(mv.y, mv.x);
            if (!btActive && !fire && in.pressed && in.pressPos.x >= W * 0.48f && !ui.Inside(atkBtn, in.pressPos) && in.pressPos.y > 70.0f) fire = true;
            activeMatch.BrawlControl(0, mv, brawlAimAng, fire, &audio, soundOn);
        }
        if (btActive && !btIsHost) {
            if (mode == GameMode::MODE_BRAWL && !activeMatch.fighters.empty()) {
                Vector2 mv{0,0}; Rectangle atkBtn = { W - 150.0f, H - 170.0f, 126.0f, 126.0f };
                if (in.pressed && in.pressPos.x < W * 0.48f && in.pressPos.y > 70.0f) { joyCenter = in.pressPos; joyActive = true; }
                if (!in.down) joyActive = false;
                if (joyActive) { Vector2 d = { in.pos.x - joyCenter.x, in.pos.y - joyCenter.y }; float l = std::hypot(d.x, d.y); if (l > 8.0f) mv = { d.x / std::max(45.0f, l), d.y / std::max(45.0f, l) }; }
                bool fire = in.down && ui.Inside(atkBtn, in.pressPos);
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