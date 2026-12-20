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

static std::string CleanAccName(const std::string& raw) {
    std::string o;
    for (char c : raw) if (std::isalnum((unsigned char)c) || c == '_' || c == '-') o.push_back(c);
    if (o.size() > 18) o.resize(18);
    return o;
}

void PallaGame::UpdateAccountPaths() {
    std::string pref = (activeAccount.empty() || activeAccount == "Ospite") ? "palla_vs_palla_" : ("acc_" + activeAccount + "_");
    saveFile = baseDataDir + pref + "save.txt";
    customFile = baseDataDir + pref + "custom.txt";
    editsFile = baseDataDir + pref + "edits.txt";
    statsFile = baseDataDir + pref + "stats.txt";
}

void PallaGame::LoadAccounts() {
    accounts.clear();
    accounts.push_back({ "Ospite", "" });
    std::ifstream f(accountsFile);
    if (f.is_open()) {
        std::string act; std::getline(f, act);
        while (!act.empty() && act.back() == '\r') act.pop_back();
        if (!act.empty()) activeAccount = act;
        int n = 0;
        if (f >> n) {
            std::string dummy; std::getline(f, dummy);
            for (int i = 0; i < n; i++) {
                std::string nm, pn; if (!std::getline(f, nm)) break; std::getline(f, pn);
                while (!nm.empty() && nm.back() == '\r') nm.pop_back();
                while (!pn.empty() && pn.back() == '\r') pn.pop_back();
                if (!nm.empty() && nm != "Ospite") accounts.push_back({ nm, pn });
            }
        }
    }
    bool found = false; for (const auto& a : accounts) if (a.name == activeAccount) found = true;
    if (!found) activeAccount = "Ospite";
    UpdateAccountPaths();
}

void PallaGame::WriteAccounts() const {
    std::ofstream f(accountsFile); if (!f.is_open()) return;
    f << activeAccount << "\n";
    int cnt = 0; for (const auto& a : accounts) if (a.name != "Ospite") cnt++;
    f << cnt << "\n";
    for (const auto& a : accounts) if (a.name != "Ospite") f << a.name << "\n" << a.pin << "\n";
}

void PallaGame::SwitchAccount(const std::string& name) {
    activeAccount = name; UpdateAccountPaths(); WriteAccounts();
    auto& db = GetBallCatalog();
    db.clear();
    for (const auto& kv : originals) db.push_back(kv.second);
    editedIds.clear(); save = SaveData{}; ballStats.clear();
    LoadCustomBalls(); LoadEdits(); LoadSave(); LoadStats();
    spriteQueue.clear(); spriteRefresh.clear();
    for (const auto& b : db) spriteRefresh.push_back(&b);
    SetToast("Account attivo: " + activeAccount);
    SND(SFX_WIN);
}

void PallaGame::CreateAccount(const std::string& rawName, const std::string& pin) {
    std::string nm = CleanAccName(rawName);
    if (nm.size() < 2) { accErr = "Usa almeno 2 lettere o numeri."; SND(SFX_KO); return; }
    for (const auto& a : accounts) if (a.name == nm) { accErr = "Account già esistente!"; SND(SFX_KO); return; }
    accounts.push_back({ nm, pin });
    accErr.clear(); accNameIn.clear(); accPinIn.clear();
    SwitchAccount(nm);
}

void PallaGame::DeleteAccount(const std::string& name) {
    if (name == "Ospite") return;
    for (size_t i = 0; i < accounts.size(); i++) if (accounts[i].name == name) { accounts.erase(accounts.begin() + (ptrdiff_t)i); break; }
    if (activeAccount == name) SwitchAccount("Ospite"); else WriteAccounts();
    SetToast("Account rimosso");
}

void PallaGame::ExportAccountBackup() {
    std::ostringstream os;
    os << "PALLA-ACC v1\nACC:" << activeAccount << "\n";
    os << "SAVE:" << save.wins << " " << save.streak << " " << save.rp << " " << save.level << " " << save.xp << " " << save.bestRank << "\n";
    for (const auto& b : GetBallCatalog()) if (b.isCustom && !b.deleted) {
        os << "===BALL===\n" << ScriptText(b);
        if (!b.pyCode.empty()) { std::string py; for (char c : b.pyCode) py.push_back(c == '\n' ? '\x02' : c); os << "#PY#" << py << "\n"; }
    }
    ClipSet(os.str());
    SetToast("Backup account copiato negli appunti!"); SND(SFX_WIN);
}

void PallaGame::ImportAccountBackup() {
    std::string raw = ClipGet();
    if (raw.rfind("PALLA-ACC v1", 0) != 0) { SetToast("Negli appunti non c'è un backup valido"); SND(SFX_KO); return; }
    std::istringstream is(raw); std::string line, curBall; int added = 0;
    auto flushBall = [&]() {
        if (curBall.empty()) return;
        std::string py;
        size_t pp = curBall.find("#PY#");
        if (pp != std::string::npos) {
            size_t pe = curBall.find('\n', pp);
            py = curBall.substr(pp + 4, (pe == std::string::npos ? curBall.size() : pe) - (pp + 4));
            for (char& c : py) if (c == '\x02') c = '\n';
            curBall.erase(pp, (pe == std::string::npos ? curBall.size() : pe + 1) - pp);
        }
        ParsedBallScript ps = ParseAIScript(curBall);
        if (!ps.name.empty()) {
            BallDef b; b.isCustom = true; b.id = NewCustomId(); b.name = ps.name; b.rarity = ps.rarity;
            b.hp = ps.hp; b.dmg = ps.dmg; b.speedMult = ps.speed; b.baseRadius = ps.size;
            b.color = ps.color; b.accentColor = ps.accentColor; b.pattern = ps.pattern; b.trailStyle = ps.trailStyle; b.contactMode = ps.contactMode;
            b.visualStyle = ps.style; b.scriptRules = ps.rules; b.pyCode = py; b.desc = ps.chatMsg;
            b.regen = ps.regen; b.shield = ps.shield; b.reflect = ps.reflect; b.lifesteal = ps.lifesteal;
            ApplyDraftTo(b, b); GetBallCatalog().push_back(b); spriteQueue.push_back(&GetBallCatalog().back()); added++;
        }
        curBall.clear();
    };
    while (std::getline(is, line)) {
        if (line == "===BALL===") { flushBall(); continue; }
        if (line.rfind("SAVE:", 0) == 0) {
            std::istringstream ss(line.substr(5)); ss >> save.wins >> save.streak >> save.rp >> save.level >> save.xp >> save.bestRank;
            if (save.level < 1) save.level = 1;
            continue;
        }
        if (line.rfind("PALLA-ACC", 0) == 0 || line.rfind("ACC:", 0) == 0) continue;
        curBall += line + "\n";
    }
    flushBall(); WriteCustomBalls(); WriteSave();
    SetToast("Ripristinate " + std::to_string(added) + " palle nell'account!"); SND(SFX_WIN);
}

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
    std::ifstream f(settingsFile); if (!f.is_open()) return; float v = 1.0f; int fps = 60, vib = 1, kc = 0, th = 0, snd = 1, mus = 1, fp = 0, sa = 0;
    if (f >> v >> fps >> vib >> kc >> th >> snd) {
        if (!(f >> mus)) mus = 1; if (!(f >> fp)) fp = 0; if (!(f >> sa)) sa = 0;
        opt.volume = std::max(0.0f, std::min(1.0f, v)); opt.fps = (fps == 30 || fps == 120) ? fps : 60;
        opt.vibration = vib != 0; opt.killcam = kc != 0; opt.theme = std::max(0, std::min(5, th)); soundOn = snd != 0;
        opt.musicOn = mus != 0; opt.freePick = fp != 0; opt.skipAim = sa != 0;
    }
}
void PallaGame::WriteSettings() const { std::ofstream f(settingsFile); if (f.is_open()) f << opt.volume << " " << opt.fps << " " << (opt.vibration ? 1 : 0) << " " << (opt.killcam ? 1 : 0) << " " << opt.theme << " " << (soundOn ? 1 : 0) << " " << (opt.musicOn ? 1 : 0) << " " << (opt.freePick ? 1 : 0) << " " << (opt.skipAim ? 1 : 0) << "\n"; }
void PallaGame::ApplySettings() { SetMasterVolume(opt.volume); SetTargetFPS(opt.fps); SetArenaTheme(opt.theme); NativeSetRefreshRate((float)opt.fps); }
void PallaGame::LoadStats() { ballStats.clear(); std::ifstream f(statsFile); if (!f.is_open()) return; std::string id; int w = 0, l = 0; while (f >> id >> w >> l) ballStats[id] = { w, l }; }
void PallaGame::WriteStats() const { std::ofstream f(statsFile); if (!f.is_open()) return; for (const auto& kv : ballStats) f << kv.first << " " << kv.second.wins << " " << kv.second.losses << "\n"; }
void PallaGame::RecordRoundStat(int winner) {
    if (training || activeMatch.fighters.empty()) return;
    auto add = [&](const BallDef* d) { if (!d) return; auto& st = ballStats[d->id]; if (winner == 0) st.wins++; else st.losses++; };
    add(selectedPrimary); if (selectedSecondary) add(selectedSecondary); WriteStats();
}
void PallaGame::LoadSave() { std::ifstream f(saveFile); if (!f.is_open()) return; std::string l; if (std::getline(f, l)) { std::istringstream iss(l); iss >> save.wins >> save.streak >> save.rp >> save.level >> save.xp >> save.bestRank; } if (save.level < 1) save.level = 1; if (save.bestRank < 1 || save.bestRank > 10) save.bestRank = 10; }
void PallaGame::WriteSave() const { std::ofstream f(saveFile); if (!f.is_open()) return; f << save.wins << " " << save.streak << " " << save.rp << " " << save.level << " " << save.xp << " " << save.bestRank << "\n"; }
void PallaGame::SetToast(const std::string& msg) { toastMsg = msg; toastTimer = 2.8f; }

static void WriteBallBlock(std::ostream& f, const BallDef& b) {
    f << b.id << " " << (int)b.rarity << " " << (int)b.color.r << " " << (int)b.color.g << " " << (int)b.color.b
      << " " << b.hp << " " << b.dmg << " " << b.speedMult << " " << b.baseRadius << " " << (b.visualStyle.empty() ? "none" : b.visualStyle) << " " << b.scriptRules.size() << " " << (b.abilityId.empty() ? "-" : b.abilityId) << " " << b.regen << " " << b.shield << " " << b.reflect << " " << b.lifesteal << " " << b.power
      << " " << (int)b.accentColor.r << " " << (int)b.accentColor.g << " " << (int)b.accentColor.b << " " << b.pattern << " " << b.trailStyle << " " << b.contactMode << "\n";
    std::string nm = b.name; for (char& c : nm) if (c == '\n' || c == '\r') c = ' ';
    std::string enc; { std::istringstream is(b.customPrompt); std::string l; while (std::getline(is, l)) { while (!l.empty() && l.back() == '\r') l.pop_back(); enc += l + "\x01"; } }
    std::string pyEnc; for (char c : b.pyCode) { if (c == '\n') pyEnc.push_back('\x02'); else if (c != '\r') pyEnc.push_back(c); }
    f << nm << "\n" << enc << "\n" << SerializeScriptRules(b.scriptRules);
    if (!pyEnc.empty()) f << "#PY#" << pyEnc << "\n";
}
static bool ReadBallBlock(std::istream& f, BallDef& b) {
    int rar = 5, r = 34, g = 211, bl = 238, rc = 0; std::string hdr; if (!std::getline(f, hdr)) return false;
    std::istringstream iss(hdr); iss >> b.id >> rar >> r >> g >> bl >> b.hp >> b.dmg >> b.speedMult >> b.baseRadius >> b.visualStyle >> rc;
    std::string ab; if (iss >> ab && ab != "-") b.abilityId = ab;
    { float rg = 0, ls = 0, pw = 1.0f; int sh = 0, rf = 0;
      if (iss >> rg >> sh >> rf >> ls) { b.regen = rg; b.shield = sh; b.reflect = rf; b.lifesteal = ls;
          if (iss >> pw) { b.power = std::max(0.2f, std::min(5.0f, pw));
              int ar=255,ag=255,ab2=255,pt=0,tr=0,cm=0;
              if (iss >> ar >> ag >> ab2 >> pt >> tr >> cm) { b.accentColor = {(unsigned char)ar,(unsigned char)ag,(unsigned char)ab2,255}; b.pattern = std::max(0,std::min(4,pt)); b.trailStyle = std::max(0,std::min(5,tr)); b.contactMode = std::max(0,std::min(2,cm)); } } } }
    if (b.id.empty()) return false;
    b.hp = std::max(50, std::min(2000, b.hp)); b.rarity = (Rarity)std::max(0, std::min(5, rar)); b.color = { (unsigned char)r, (unsigned char)g, (unsigned char)bl, 255 };
    std::getline(f, b.name); std::getline(f, b.customPrompt); for (char& c : b.customPrompt) if (c == '\x01') c = '\n';
    std::string block; for (int k = 0; k < rc; k++) { std::string rl; if (!std::getline(f, rl)) break; block += rl + "\n"; }
    b.scriptRules = DeserializeScriptRules(block);
    if (f.peek() == '#') { std::string pyL; std::getline(f, pyL); if (pyL.rfind("#PY#", 0) == 0) { b.pyCode = pyL.substr(4); for (char& c : b.pyCode) if (c == '\x02') c = '\n'; } }
    ParsedBallScript ps = ParseAIScript(b.customPrompt); if (!ps.chatMsg.empty()) b.desc = ps.chatMsg;
    return true;
}

void PallaGame::LoadCustomBalls() { std::ifstream f(customFile); if (!f.is_open()) return; int count = 0; if (!(f >> count)) return; std::string d; std::getline(f, d); for (int i = 0; i < count; i++) { BallDef b; b.isCustom = true; if (!ReadBallBlock(f, b)) break; if (b.desc.empty()) b.desc = "Palla custom"; GetBallCatalog().push_back(b); } }
void PallaGame::WriteCustomBalls() const { std::ofstream f(customFile); if (!f.is_open()) return; std::vector<const BallDef*> cs; for (const auto& b : GetBallCatalog()) if (b.isCustom && !b.deleted) cs.push_back(&b); f << cs.size() << "\n"; for (const auto* b : cs) WriteBallBlock(f, *b); }
void PallaGame::LoadEdits() { std::ifstream f(editsFile); if (!f.is_open()) return; int count = 0; if (!(f >> count)) return; std::string d; std::getline(f, d); for (int i = 0; i < count; i++) { BallDef e; if (!ReadBallBlock(f, e)) break; for (auto& b : GetBallCatalog()) if (!b.isCustom && b.id == e.id) { b.name = e.name; b.rarity = e.rarity; b.color = e.color; b.accentColor = e.accentColor; b.pattern = e.pattern; b.trailStyle = e.trailStyle; b.contactMode = e.contactMode; b.hp = e.hp; b.dmg = e.dmg; b.speedMult = e.speedMult; b.baseRadius = e.baseRadius; b.visualStyle = e.visualStyle; b.scriptRules = e.scriptRules; b.pyCode = e.pyCode; b.regen = e.regen; b.shield = e.shield; b.reflect = e.reflect; b.lifesteal = e.lifesteal; b.power = e.power; if (!e.desc.empty()) b.desc = e.desc; editedIds.insert(b.id); } } }
void PallaGame::WriteEdits() const { std::ofstream f(editsFile); if (!f.is_open()) return; f << editedIds.size() << "\n"; for (const auto& id : editedIds) for (const auto& b : GetBallCatalog()) if (b.id == id) { BallDef c = b; c.customPrompt = ScriptText(b); WriteBallBlock(f, c); } }

void PallaGame::Init(const std::string& dataDir) {
    baseDataDir = dataDir;
    LocalLlmSetDataDir(dataDir);
    accountsFile = dataDir + "palla_accounts.txt";
    keyFile = dataDir + "palla_gemini_key.txt";
    settingsFile = dataDir + "palla_vs_palla_settings.txt";
    audio = Audio_Init(); ui.Init(); GfxInit();
    previewTex = LoadRenderTexture(640, 480); SetTextureFilter(previewTex.texture, TEXTURE_FILTER_BILINEAR);
    trainDummy.id = "__dummy"; trainDummy.name = "Sacco 1000 HP"; trainDummy.isDummy = true; trainDummy.frozen = true; trainDummy.hp = 1000; trainDummy.dmg = 0; trainDummy.speedMult = 0.0f; trainDummy.baseRadius = 1.4f; trainDummy.color = { 148, 163, 184, 255 }; trainDummy.rarity = Rarity::Raro; trainDummy.visualStyle = "none";
    { ParsedBallScript ps = ParseAIScript("NAME: Titano\nHP: 900\nDMG: 16\nSPEED: 0.8\nSIZE: 1.9\nRARITY: ULTRA\nCOLOR: 190,40,70\nSTYLE: crown\nSHIELD: 150\nREGEN: 2\n"
          "RULE: trig=EVERY act=SHOCKWAVE int=\"6\" rad=\"4\" amt=\"16\"\nRULE: trig=EVERY act=PROJ int=\"2.4\" cnt=\"9\" ang=\"angle\" spd=\"9\" amt=\"7\" rad=\"0.3\"\nRULE: trig=EVERY act=SPAWN_MINION int=\"14\" cnt=\"2\" amt=\"35\"\n"
          "RULE: trig=WHEN act=BLACK_HOLE cond=\"hppct<30\" x=\"ex\" y=\"ey\" dur=\"4\" rad=\"3\" amt=\"5\" spd=\"14\" once=\"1\"\n");
      bossDef.id = "__boss"; bossDef.name = "Titano"; bossDef.hp = ps.hp; bossDef.dmg = ps.dmg; bossDef.speedMult = ps.speed; bossDef.baseRadius = ps.size; bossDef.rarity = ps.rarity; bossDef.color = ps.color;
      bossDef.visualStyle = ps.style; bossDef.shield = ps.shield; bossDef.regen = ps.regen; bossDef.scriptRules = ps.rules; bossDef.desc = "Il boss da 900 HP!"; }
    for (const auto& b : GetBallCatalog()) originals[b.id] = b;
    LoadAccounts(); LoadKey(); LoadCustomBalls(); LoadEdits(); LoadSave(); LoadStats(); LoadSettings(); ApplySettings(); modalKey = geminiApiKey; Warmup();
    const auto& db = GetBallCatalog();
    demoMatch.Init({ { &db[0], nullptr } }, { { &db[1], nullptr } }, true, false, 0.4f, 0, 0, 1.0f, 0.0f);
    for (const auto& b : db) BuildSprite(&b);
}
void PallaGame::Shutdown() {
    StopRate(); AiCancel(); if (aiThread.joinable()) aiThread.join(); LocalLlmShutdown(); PyVmShutdown();
    for (auto& kv : sprites) UnloadRenderTexture(kv.second); sprites.clear();
    if (previewTex.id > 0) UnloadRenderTexture(previewTex);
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
    allyHearts = 3; enemyHearts = (mode == GameMode::MODE_BOSS || mode == GameMode::MODE_SURVIVAL) ? 1 : 3;
    roundNum = 1; upgHp = 0; upgDmg = 0; upgSpd = 1.0f; upgRegen = 0.0f; PrepareNextRound();
}
void PallaGame::PrepareNextRound() {
    selectedPrimary = nullptr; selectedSecondary = nullptr; pickingSecondFusion = false;
    const auto& db = GetBallCatalog(); auto pickE = [&]() -> const BallDef* { size_t i = rand() % db.size(); while (db[i].deleted) i = (i + 1) % db.size(); return &db[i]; };
    roundEnemies.clear();
    if (mode == GameMode::MODE_2V2) { roundEnemies.push_back({ pickE(), nullptr }); roundEnemies.push_back({ pickE(), nullptr }); roundAlly = pickE(); }
    else if (mode == GameMode::MODE_FUSION) { roundEnemies.push_back({ pickE(), pickE() }); roundAlly = nullptr; }
    else if (mode == GameMode::MODE_BOSS) { roundEnemies.push_back({ &bossDef, nullptr }); roundAlly = nullptr; }
    else { roundEnemies.push_back({ pickE(), nullptr }); roundAlly = nullptr; }
    roundMut = (mutator == 7) ? 1 + rand() % 6 : mutator;
    RollDraftThree(); state = GameState::DRAFT; SND(SFX_CLICK);
}
void PallaGame::ApplyMutator(ArenaMatch& m, int mut) {
    if (m.showdown) return;
    switch (mut) {
        case 1: m.timeMul = 0.6f; break;
        case 2: for (auto& f : m.fighters) f.r *= 1.45f; break;
        case 3: { static const float px[4] = { -3.2f, 3.2f, -3.2f, 3.2f }, py[4] = { -3.0f, -3.0f, 3.0f, 3.0f }; for (int i = 0; i < 4; i++) m.tempWalls.push_back({ -1, { px[i] - 0.7f, py[i] - 0.7f, 1.4f, 1.4f }, 1e9f, true, { 96, 116, 170, 255 } }); break; }
        case 4: m.dmgMul = 2.0f; break;
        case 5: for (auto& f : m.fighters) { f.maxHp = std::max(1, f.maxHp / 2); f.hp = std::min(f.hp, f.maxHp); } break;
        case 6: for (auto& f : m.fighters) { f.speedMult *= 1.5f; f.vel.x *= 1.5f; f.vel.y *= 1.5f; } break;
        default: break;
    }
}
void PallaGame::BeginAimPhase() {
    aimAngle = 0.0f; aimTimer = 4.0f;
    if (mode == GameMode::MODE_SURVIVAL) { LaunchRound(); return; }
    std::vector<std::pair<const BallDef*, const BallDef*>> allies = { { selectedPrimary, selectedSecondary } };
    if (roundAlly) allies.push_back({ roundAlly, nullptr });
    activeMatch.Init(allies, roundEnemies, false, mode == GameMode::MODE_RANKED, aimAngle, upgHp, upgDmg, upgSpd, upgRegen);
    ApplyMutator(activeMatch, roundMut);
    if (opt.skipAim) { LaunchRound(); return; }
    state = GameState::AIM;
}
void PallaGame::LaunchRound() {
    if (mode == GameMode::MODE_SURVIVAL) {
        std::vector<const BallDef*> foes;
        const auto& db = GetBallCatalog();
        for (int i = 0; i < 9; i++) { size_t k = rand() % db.size(); while (db[k].deleted) k = (k + 1) % db.size(); foes.push_back(&db[k]); }
        activeMatch.InitShowdown(selectedPrimary, foes);
        joyActive = false; killCam = 0; killCamPlayed = false; state = GameState::ARENA; return;
    }
    std::vector<std::pair<const BallDef*, const BallDef*>> allies = { { selectedPrimary, selectedSecondary } };
    if (roundAlly) allies.push_back({ roundAlly, nullptr });
    activeMatch.Init(allies, roundEnemies, false, mode == GameMode::MODE_RANKED, aimAngle, upgHp, upgDmg, upgSpd, upgRegen);
    ApplyMutator(activeMatch, roundMut);
    killCam = 0; killCamPlayed = false; state = GameState::ARENA;
}
void PallaGame::OnRoundEnded() {
    if (training) { OnTrainRoundEnded(); return; }
    lastRoundWinner = activeMatch.winnerTeam;
    RecordRoundStat(lastRoundWinner);
    if (mode == GameMode::MODE_SURVIVAL) {
        showdownRank = activeMatch.showdownFinishRank;
        showdownCubes = activeMatch.fighters.empty() ? 0 : activeMatch.fighters[0].cubes;
        save.bestRank = std::min(save.bestRank, showdownRank);
        FinishMatch(showdownRank == 1);
        return;
    }
    if (lastRoundWinner == 0) enemyHearts--; else allyHearts--;
    if (allyHearts <= 0 || enemyHearts <= 0) FinishMatch(enemyHearts <= 0);
    else { roundNum++; roundBannerTimer = 0.55f; state = GameState::ROUND_END; SND(lastRoundWinner == 0 ? SFX_WIN : SFX_KO); }
}
void PallaGame::FinishMatch(bool won) {
    int xp = won ? 100 : 50, rpD = 0;
    if (mode == GameMode::MODE_BOSS) xp = won ? 250 : 60;
    if (mode == GameMode::MODE_SURVIVAL) xp = (showdownRank == 1 ? 200 : (showdownRank <= 3 ? 120 : 60));
    if (won) { save.wins++; save.streak++; if (mode == GameMode::MODE_RANKED) rpD = 30; SND(SFX_WIN); }
    else { save.streak = 0; if (mode == GameMode::MODE_RANKED) rpD = -15; SND(SFX_KO); }
    if (opt.vibration) NativeVibrate(won ? 90 : 160);
    save.rp = std::max(0, save.rp + rpD); save.xp += xp; bool lvlUp = false;
    while (save.xp >= save.level * 100) { save.xp -= save.level * 100; save.level++; lvlUp = true; }
    WriteSave(); resultInfo = { won, xp, rpD, lvlUp, activeMatch.time, showdownRank }; state = GameState::RESULT;
}

void PallaGame::OpenAiChatStudio() {
    if (!aiEditMode && (AiBusyHere() || aiUnseen)) { aiUnseen = false; state = GameState::AI_CHAT; SND(SFX_CLICK); return; }
    draftCustom = BallDef{}; draftCustom.name = "Nuova Palla"; draftCustom.rarity = Rarity::Epico; draftCustom.color = Pal::Cyan;
    draftCustom.hp = 100; draftCustom.dmg = 8; draftCustom.speedMult = 1.0f; draftCustom.baseRadius = 1.15f; draftCustom.visualStyle = "none"; draftCustom.isCustom = true;
    chatHistory.clear(); ChatTurn g; g.isUser = false; g.text = "Descrivimi la tua palla! Usa Gemini Online oppure 'Modo: Locale 0ms' offline.";
    chatHistory.push_back(g); chatInput.clear(); chatStick = true; nativeTarget = 0; aiEditMode = false; aiJobId++; aiRetried = false; liveActive = false; if (aiBusy.load()) AiCancel(); Warmup();
    state = GameState::AI_CHAT; SND(SFX_CLICK);
    if (geminiApiKey.empty() && aiMode < 2) { keyModal = true; modalKey.clear(); modalError.clear(); modalOffer = false; }
}
void PallaGame::StartAiJob(AiJob kind, const std::string& hiddenTurn) {
    if (aiBusy.load()) return; if (aiThread.joinable()) aiThread.join();
    aiBusy.store(true); aiBusyTime = 0.0f; liveActive = false; liveChat.clear(); liveSeen.clear(); liveDraft = draftCustom; liveTimer = 0.0f;
    unsigned sid = aiJobId; aiRunSid.store(sid); aiRunKind.store((int)kind); AiBeginRequest();
    std::string key = (kind == AiJob::VERIFY) ? modalKey : geminiApiKey, cur = draftCustom.customPrompt;
    std::vector<ChatTurn> hist = chatHistory; if (!hiddenTurn.empty()) { ChatTurn h; h.isUser = true; h.text = hiddenTurn; hist.push_back(h); }
    if (kind == AiJob::CHAT) NativeAiJobStarted();
    aiThread = std::thread([this, kind, key, hist, cur, sid]() {
        AiResult r; try { r = (kind == AiJob::VERIFY) ? GeminiCheckKey(key) : GeminiGenerate(key, hist, cur); } catch (...) { r.error = "Errore interno AI"; }
        { std::lock_guard<std::mutex> lk(aiMutex); aiResult = r; aiJobKind = kind; aiResultSid = sid; aiReplyReady = true; }
        aiBusy.store(false);
    });
}
void PallaGame::SendAiChatMessage() {
    std::string msg = chatInput; while (!msg.empty() && (msg.back() == ' ' || msg.back() == '\n')) msg.pop_back();
    if (msg.empty() || aiBusy.load()) return;
    if (aiMode == 2) { ChatTurn u; u.isUser = true; u.text = msg; chatHistory.push_back(u); chatInput.clear(); chatStick = true; HandleAiResult(LocalAiGenerate(chatHistory, draftCustom.customPrompt), AiJob::CHAT); return; }
    if (aiMode == 3) { ChatTurn u; u.isUser = true; u.text = msg; chatHistory.push_back(u); chatInput.clear(); chatStick = true; if (LocalLlmHasModelFile()) StartAiJob(AiJob::CHAT); else HandleAiResult(LocalAiGenerate(chatHistory, draftCustom.customPrompt), AiJob::CHAT); return; }
    if (geminiApiKey.empty()) { keyModal = true; modalKey.clear(); modalError.clear(); return; }
    ChatTurn u; u.isUser = true; u.text = msg; chatHistory.push_back(u); chatInput.clear(); chatStick = true; aiRetried = false; StartAiJob(AiJob::CHAT);
}
void PallaGame::ApplyLiveText(const std::string& text) { (void)text; }
void PallaGame::HandleAiResult(const AiResult& r, AiJob kind) {
    if (AiGetModel() != savedModel && !AiGetModel().empty()) { savedModel = AiGetModel(); WriteKey(); }
    if (kind == AiJob::VERIFY) { if (r.ok) { geminiApiKey = SanitizeApiKey(modalKey); WriteKey(); keyModal = false; modalError.clear(); SetToast("API Key OK: " + r.model); SND(SFX_WIN); } else { modalError = r.error; modalOffer = !r.keyProblem; SND(SFX_KO); } return; }
    if (r.cancelled) return;
    if (!r.ok) { ChatTurn e; e.isUser = false; e.isError = true; e.text = r.error; chatHistory.push_back(e); chatStick = true; SND(SFX_KO); return; }
    ParsedBallScript ps = ParseAIScript(r.text);
    if (!ps.ok) { ChatTurn e; e.isUser = false; e.isError = true; e.text = "Risposta non valida, riprova o passa a Locale 0ms."; chatHistory.push_back(e); chatStick = true; SND(SFX_KO); return; }
    if (!ps.name.empty()) draftCustom.name = ps.name;
    draftCustom.rarity = ps.rarity; draftCustom.hp = ps.hp; draftCustom.dmg = ps.dmg; draftCustom.speedMult = ps.speed; draftCustom.baseRadius = ps.size;
    draftCustom.color = ps.color; draftCustom.accentColor = ps.accentColor; draftCustom.pattern = ps.pattern; draftCustom.trailStyle = ps.trailStyle; draftCustom.contactMode = ps.contactMode;
    draftCustom.visualStyle = ps.style; draftCustom.scriptRules = ps.rules; draftCustom.isCustom = true; draftCustom.customPrompt = r.text;
    draftCustom.regen = ps.regen; draftCustom.shield = ps.shield; draftCustom.reflect = ps.reflect; draftCustom.lifesteal = ps.lifesteal;
    draftCustom.desc = ps.chatMsg.empty() ? ("Creata " + draftCustom.name) : ps.chatMsg;
    ChatTurn m; m.isUser = false; m.text = r.text; m.shown = draftCustom.desc; chatHistory.push_back(m); chatStick = true; SND(SFX_WIN);
}
void PallaGame::SaveCustomBall(bool testImmediately) {
    if (draftCustom.scriptRules.empty() && draftCustom.pyCode.empty()) return;
    BallDef b = draftCustom; b.isCustom = true; b.id = NewCustomId();
    GetBallCatalog().push_back(b); save.customIds.push_back(b.id); WriteCustomBalls(); WriteSave();
    spriteQueue.push_back(&GetBallCatalog().back());
    if (testImmediately) StartTraining(GetBallCatalog().back(), GameState::AI_CHAT);
    else { SetToast("Palla salvata!"); state = GameState::COLLECTION; collScroll = 1e6f; }
    SND(SFX_WIN);
}

void PallaGame::AppendTyped(std::string& t, size_t maxLen, bool singleLine) {
    const InputState& in = ui.in;
    for (int i = 0; i < in.backspaces && !t.empty(); i++) { size_t k = t.size() - 1; while (k > 0 && ((unsigned char)t[k] & 0xC0) == 0x80) k--; t.erase(k); }
    auto add = [&](const std::string& s) { for (char c : s) { if ((unsigned char)c < 32 && c != '\n') continue; if (c == '\n' && singleLine) continue; if (t.size() < maxLen) t.push_back(c); } };
    if (!in.typed.empty()) add(in.typed);
    if (in.ctrlV) { std::string cl = ClipGet(); if (!cl.empty()) add(cl); }
}

void PallaGame::HandleBack() {
    if (syntaxOpen) { syntaxOpen = false; return; }
    if (codeOpen) { codeOpen = false; return; }
    if (diagOpen) { diagOpen = false; return; }
    if (ruleEdit) { ruleEdit = false; return; }
    if (keyModal) { keyModal = false; return; }
    if (training && (state == GameState::ARENA || state == GameState::ROUND_END || state == GameState::RESULT)) { ExitTraining(); return; }
    if (state == GameState::AI_CHAT && aiEditMode) { state = GameState::EDIT; return; }
    if (state == GameState::EDIT || state == GameState::AI_CHAT) { Go(GameState::COLLECTION); return; }
    if (state != GameState::LOBBY) Go(GameState::LOBBY);
}

void PallaGame::Logic(float dt) {
    const InputState& in = ui.in;
    Audio_UpdateMusic(&audio, soundOn && opt.musicOn, opt.volume);
    if (toastTimer > 0.0f) toastTimer -= dt;
    if (delConfirm > 0.0f) delConfirm -= dt;
    if (rateFinished.exchange(false)) { if (rateThread.joinable()) rateThread.join(); std::lock_guard<std::mutex> lk(rateMx); if (rateOk.load()) { if (rateKind.load() == 1) rateHave = !rateResults.empty(); else if (!rateResults.empty()) { editWinrate = rateResults[0].winrate; editRated = true; } } }
    if (aiBusy.load()) aiBusyTime += dt;
    AiResult r; AiJob k = AiJob::NONE; bool got = false; unsigned sid = 0;
    { std::lock_guard<std::mutex> lk(aiMutex); if (aiReplyReady) { aiReplyReady = false; r = aiResult; k = aiJobKind; sid = aiResultSid; got = true; } }
    if (got && (k == AiJob::VERIFY || sid == aiJobId)) HandleAiResult(r, k);

    if (in.nativeTextReady) {
        if (nativeTarget == 1) { chatInput = in.nativeText; SendAiChatMessage(); }
        else if (nativeTarget == 2) { modalKey = in.nativeText; modalError.clear(); }
        else if (nativeTarget == 3) { editDraft.name = in.nativeText.substr(0, 40); }
        else if (nativeTarget == 4) { editDraft.desc = in.nativeText.substr(0, 200); }
        else if (nativeTarget == 5) { codeBuf = in.nativeText; codeErr.clear(); }
        else if (nativeTarget == 7) { collSearch = in.nativeText.substr(0, 40); collScroll = 0; }
        else if (nativeTarget == 8) { accNameIn = in.nativeText.substr(0, 18); }
        else if (nativeTarget == 9) { accPinIn = in.nativeText.substr(0, 16); }
        else if (nativeTarget == 6) {
            std::string val = in.nativeText;
            if (ruleTextTarget == 1) ruleDraft.cond = val; else if (ruleTextTarget == 2) ruleDraft.amt = val; else if (ruleTextTarget == 3) ruleDraft.interval = val; else if (ruleTextTarget == 4) ruleDraft.strArg = val; else if (ruleTextTarget == 5) ruleDraft.ang = val; else if (ruleTextTarget == 6) ruleDraft.cnt = val; else if (ruleTextTarget == 7) ruleDraft.dur = val; else if (ruleTextTarget == 8) ruleDraft.rad = val; else if (ruleTextTarget == 9) ruleDraft.spd = val; else if (ruleTextTarget == 10) ruleDraft.x = val; else if (ruleTextTarget == 11) ruleDraft.y = val; else if (ruleTextTarget == 12) ruleDraft.w = val; else if (ruleTextTarget == 13) ruleDraft.h = val;
            ruleTextTarget = 0;
        }
        nativeTarget = 0;
    }
    if (keyModal) AppendTyped(modalKey, 220, true);
    else if (codeOpen) AppendTyped(codeBuf, 8000, false);
    else if (state == GameState::ACCOUNT && accFocus == 1) AppendTyped(accNameIn, 18, true);
    else if (state == GameState::ACCOUNT && accFocus == 2) AppendTyped(accPinIn, 16, true);
    else if (state == GameState::COLLECTION && collFocus == 1) AppendTyped(collSearch, 40, true);
    else if (state == GameState::AI_CHAT) { AppendTyped(chatInput, 400, true); if (in.enter) SendAiChatMessage(); }
    else if (state == GameState::EDIT && editFocus == 1) AppendTyped(editDraft.name, 26, true);
    else if (state == GameState::EDIT && editFocus == 2) AppendTyped(editDraft.desc, 160, true);
    if (in.back) HandleBack();

    if (state == GameState::AIM) {
        aimTimer -= dt; Rectangle lr = { W - 260.0f, H - 96.0f, 230.0f, 68.0f };
        if (in.down && !ui.Inside(lr, in.pressPos) && in.pressPos.y > 68.0f && !activeMatch.fighters.empty()) {
            Vector2 sp = GetWorldToScreen({ activeMatch.fighters[0].pos.x, activeMatch.fighters[0].r, activeMatch.fighters[0].pos.y }, curCam);
            sp.x /= ui.scale; sp.y /= ui.scale;
            if (hypot(in.pos.x - sp.x, in.pos.y - sp.y) > 10.0f) { aimAngle = atan2f(in.pos.y - sp.y, in.pos.x - sp.x); activeMatch.fighters[0].look = aimAngle; }
        }
        if (aimTimer <= 0.0f) { LaunchRound(); return; }
    }
    if (state == GameState::ROUND_END) {
        if (in.pressed) roundBannerTimer = 0.0f;
        roundBannerTimer -= dt;
        if (roundBannerTimer <= 0.0f) {
            if (training) { StartTrainRound(); return; }
            if (mode == GameMode::MODE_TOURNAMENT) { upgOptions[0] = rand() % 4; upgOptions[1] = (upgOptions[0] + 1) % 4; upgOptions[2] = (upgOptions[0] + 2) % 4; state = GameState::UPGRADE; }
            else PrepareNextRound();
        }
        return;
    }
    if (state == GameState::LOBBY) demoMatch.Update(dt, &audio, false);
    if (state == GameState::ARENA) {
        if (activeMatch.showdown && !activeMatch.ended && !activeMatch.fighters.empty()) {
            Vector2 mv{0,0};
            if (IsKeyDown(KEY_W)||IsKeyDown(KEY_UP)) mv.y-=1; if (IsKeyDown(KEY_S)||IsKeyDown(KEY_DOWN)) mv.y+=1;
            if (IsKeyDown(KEY_A)||IsKeyDown(KEY_LEFT)) mv.x-=1; if (IsKeyDown(KEY_D)||IsKeyDown(KEY_RIGHT)) mv.x+=1;
            Rectangle atkBtn = { W - 166.0f, H - 180.0f, 134.0f, 134.0f };
            if (in.pressed && in.pressPos.x < W * 0.48f && in.pressPos.y > 76.0f) { joyCenter = in.pressPos; joyActive = true; }
            if (!in.down) joyActive = false;
            if (joyActive) { Vector2 d = { in.pos.x - joyCenter.x, in.pos.y - joyCenter.y }; float l = std::hypot(d.x, d.y); if (l > 8.0f) mv = { d.x / std::max(45.0f, l), d.y / std::max(45.0f, l) }; }
            bool fire = IsKeyDown(KEY_SPACE) || IsKeyDown(KEY_F) || (in.down && ui.Inside(atkBtn, in.pressPos));
            // Auto-aim verso il nemico più vicino (o direzione movimento)
            int bestE = -1; float bestD = 1e9f; const auto& me = activeMatch.fighters[0];
            for (int j = 1; j < (int)activeMatch.fighters.size(); j++) if (activeMatch.fighters[j].hp > 0) {
                float d = hypotf(activeMatch.fighters[j].pos.x - me.pos.x, activeMatch.fighters[j].pos.y - me.pos.y);
                if (activeMatch.fighters[j].inBush && d > 4.2f) continue;
                if (d < bestD) { bestD = d; bestE = j; }
            }
            if (bestE >= 0) brawlAimAng = atan2f(activeMatch.fighters[bestE].pos.y - me.pos.y, activeMatch.fighters[bestE].pos.x - me.pos.x);
            else if (std::hypot(mv.x, mv.y) > 0.1f) brawlAimAng = atan2f(mv.y, mv.x);
            activeMatch.BrawlControl(0, mv, brawlAimAng, fire, &audio, soundOn);
        }
        if (!trainSettings) for (int s = 0; s < simSpeed; s++) if (!activeMatch.ended) activeMatch.Update(dt, &audio, soundOn);
        if (training && !trainSettings && !activeMatch.ended && activeMatch.time >= 60.0f) { activeMatch.ended = true; activeMatch.winnerTeam = -1; }
        if (activeMatch.ended) OnRoundEnded();
    }
}

void PallaGame::Frame(float dt, const InputState& in, float virtW, float uiScale) {
    W = virtW; H = (float)GetScreenHeight() / uiScale; ui.Begin(in, virtW, uiScale); ui.H = H; globalTime += dt; frameDt = dt;
    if ((state == GameState::ARENA || state == GameState::ROUND_END) && activeMatch.showdown && !activeMatch.fighters.empty())
        curCam = MakeShowdownCamera(activeMatch.fighters[0].pos, activeMatch.shake);
    else
        curCam = MakeArenaCamera((state == GameState::ARENA || state == GameState::ROUND_END) ? activeMatch.shake : 0.0f);
    Logic(dt);
    while (!spriteQueue.empty()) { BuildSprite(spriteQueue.back()); spriteQueue.pop_back(); }
    while (!spriteRefresh.empty()) { BuildSprite(spriteRefresh.back(), true); spriteRefresh.pop_back(); }
    if (state == GameState::EDIT) RenderBallSprite(&editDraft, previewTex, globalTime * 0.8f, true);
    if (state == GameState::AI_CHAT) RenderBallSprite((AiBusyHere() && liveActive) ? &liveDraft : &draftCustom, previewTex, globalTime * 0.8f, true);

    ClearBackground(Pal::Bg0);
    Camera2D c2 = { { 0, 0 }, { 0, 0 }, 0.0f, uiScale };
    BeginMode2D(c2); DrawBackdrop(ui, globalTime); EndMode2D();

    if (state == GameState::LOBBY) RenderArena3D(demoMatch, curCam, globalTime);
    else if (state == GameState::AIM && !activeMatch.fighters.empty()) { AimInfo ai = { activeMatch.fighters[0].pos, aimAngle, globalTime }; RenderArena3D(activeMatch, curCam, globalTime, &ai); }
    else if (state == GameState::ARENA || state == GameState::ROUND_END) RenderArena3D(activeMatch, curCam, globalTime);

    BeginMode2D(c2);
    if (keyModal || trainSettings || diagOpen || ruleEdit || codeOpen || syntaxOpen) ui.enabled = false;
    switch (state) {
        case GameState::LOBBY: ScreenLobby(); break;
        case GameState::COLLECTION: ScreenCollection(); break;
        case GameState::AI_CHAT: ScreenAiChat(); break;
        case GameState::DRAFT: ScreenDraft(); break;
        case GameState::AIM: ScreenAim(); break;
        case GameState::ARENA: case GameState::ROUND_END: ScreenArena(); break;
        case GameState::UPGRADE: ScreenUpgrade(); break;
        case GameState::RESULT: ScreenResult(); break;
        case GameState::EDIT: ScreenEdit(); break;
        case GameState::TIER: ScreenTier(); break;
        case GameState::SETTINGS: ScreenSettings(); break;
        case GameState::ACCOUNT: ScreenAccount(); break;
    }
    DrawVignette(ui, 36);
    Toast();
    if (trainSettings && training && state == GameState::ARENA) TrainSettingsModal();
    if (keyModal) KeyModal();
    if (diagOpen) DiagModal();
    if (ruleEdit) RuleEditorModal();
    if (codeOpen) CodeModal();
    if (syntaxOpen) SyntaxModal();
    EndMode2D();
}