#include "local_llm.hpp"
#include "ball_vm.hpp"
#include "llama.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

#ifdef __ANDROID__
#include "raymob.h"
#include <android/asset_manager.h>
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define NOGDI
#define NOUSER
#include <windows.h>
#include <winhttp.h>
#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif
#endif

static std::string g_dataDir;
static std::mutex g_llmMx;
static llama_model* g_model = nullptr;
static bool g_backendInited = false;
static std::atomic<bool> g_cancel{false};
static std::mutex g_streamMx;
static std::string g_stream;

static std::atomic<bool> g_dlRunning{false};
static std::atomic<long long> g_dlGot{0}, g_dlTotal{0};

void LocalLlmSetDataDir(const std::string& dir) { g_dataDir = dir; }
void LocalLlmCancel() { g_cancel.store(true); }
std::string LocalLlmStreamPartial() { std::lock_guard<std::mutex> lk(g_streamMx); return g_stream; }
bool LocalLlmIsLoaded() { std::lock_guard<std::mutex> lk(g_llmMx); return g_model != nullptr; }
bool LocalLlmDownloading() { return g_dlRunning.load(); }
void LocalLlmDownloadProgress(long long& g, long long& t) { g = g_dlGot.load(); t = g_dlTotal.load(); }

static bool FileValid(const std::string& p) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    return f.is_open() && f.tellg() > 50000000LL;
}

static std::string ModelPath() {
    std::string p1 = g_dataDir + "model.gguf";
    if (FileValid(p1)) return p1;
    if (FileValid("model.gguf")) return "model.gguf";
    return p1;
}

bool LocalLlmHasModelFile() {
    if (FileValid(ModelPath())) return true;
#ifdef __ANDROID__
    struct android_app* app = GetAndroidApp();
    if (app && app->activity && app->activity->assetManager) {
        AAsset* a = AAssetManager_open(app->activity->assetManager, "model.gguf", AASSET_MODE_UNKNOWN);
        if (a) { off_t len = AAsset_getLength(a); AAsset_close(a); if (len > 50000000) return true; }
    }
#endif
    return false;
}

static bool ExtractModelIfAndroid() {
    std::string dst = g_dataDir + "model.gguf";
    if (FileValid(dst)) return true;
#ifdef __ANDROID__
    struct android_app* app = GetAndroidApp();
    if (!app || !app->activity || !app->activity->assetManager) return false;
    AAsset* a = AAssetManager_open(app->activity->assetManager, "model.gguf", AASSET_MODE_STREAMING);
    if (!a) return false;
    std::string tmp = dst + ".tmp";
    std::ofstream out(tmp, std::ios::binary);
    if (!out.is_open()) { AAsset_close(a); return false; }
    std::vector<char> buf(4 * 1024 * 1024);
    int rd = 0;
    while ((rd = AAsset_read(a, buf.data(), buf.size())) > 0) out.write(buf.data(), rd);
    out.close();
    AAsset_close(a);
    std::rename(tmp.c_str(), dst.c_str());
    return FileValid(dst);
#else
    return false;
#endif
}

void LocalLlmStartDownload() {
#ifdef _WIN32
    if (g_dlRunning.exchange(true)) return;
    g_dlGot.store(0); g_dlTotal.store(418000000LL);
    std::string dst = g_dataDir + "model.gguf";
    std::thread([dst]() {
        HINTERNET hS = WinHttpOpen(L"PallaVsPalla/3.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!hS) hS = WinHttpOpen(L"PallaVsPalla/3.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        bool ok = false;
        if (hS) {
            HINTERNET hC = WinHttpConnect(hS, L"huggingface.co", INTERNET_DEFAULT_HTTPS_PORT, 0);
            if (hC) {
                const wchar_t* paths[2] = {
                    L"/bartowski/Qwen2.5-0.5B-Instruct-GGUF/resolve/main/Qwen2.5-0.5B-Instruct-Q4_K_M.gguf",
                    L"/Qwen/Qwen2.5-0.5B-Instruct-GGUF/resolve/main/qwen2.5-0.5b-instruct-q4_k_m.gguf"
                };
                for (int i = 0; i < 2 && !ok; i++) {
                    HINTERNET hR = WinHttpOpenRequest(hC, L"GET", paths[i], nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
                    if (hR) { DWORD rp = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS; WinHttpSetOption(hR, WINHTTP_OPTION_REDIRECT_POLICY, &rp, sizeof(rp)); }
                    if (hR && WinHttpSendRequest(hR, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(hR, nullptr)) {
                        DWORD code = 0, sz = sizeof(code);
                        WinHttpQueryHeaders(hR, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz, WINHTTP_NO_HEADER_INDEX);
                        if (code >= 200 && code < 300) {
                            wchar_t cl[64] = {}; DWORD clSz = sizeof(cl);
                            if (WinHttpQueryHeaders(hR, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, cl, &clSz, WINHTTP_NO_HEADER_INDEX)) {
                                long long tl = _wtoi64(cl); if (tl > 50000000LL) g_dlTotal.store(tl);
                            }
                            std::string tmp = dst + ".tmp";
                            std::ofstream out(tmp, std::ios::binary);
                            if (out.is_open()) {
                                DWORD avail = 0; std::vector<char> buf(262144);
                                while (WinHttpQueryDataAvailable(hR, &avail) && avail > 0) {
                                    DWORD toRead = avail > buf.size() ? (DWORD)buf.size() : avail, rd = 0;
                                    if (!WinHttpReadData(hR, buf.data(), toRead, &rd) || rd == 0) break;
                                    out.write(buf.data(), rd);
                                    g_dlGot.fetch_add((long long)rd);
                                }
                                out.close();
                                if (FileValid(tmp)) { std::remove(dst.c_str()); std::rename(tmp.c_str(), dst.c_str()); ok = true; }
                            }
                        }
                    }
                    if (hR) WinHttpCloseHandle(hR);
                }
                WinHttpCloseHandle(hC);
            }
            WinHttpCloseHandle(hS);
        }
        g_dlRunning.store(false);
    }).detach();
#endif
}

void LocalLlmShutdown() {
    std::lock_guard<std::mutex> lk(g_llmMx);
    if (g_model) { llama_model_free(g_model); g_model = nullptr; }
    if (g_backendInited) { llama_backend_free(); g_backendInited = false; }
}

static const char* kLocalSysPrompt =
R"(Sei il creatore di palle per Palla VS Palla 3D (arena quadrata x,y da -7 a +7).
Rispondi SOLO nel formato esatto con righe pure, niente markdown:
CHAT: <breve descrizione in italiano>
NAME: <nome max 20 char>
RARITY: <RARO|SUPER RARO|EPICO|MITICO|LEGGENDARIO|ULTRA>
HP: 100
DMG: <0..30>
SPEED: <0.5..2.5>
SIZE: <0.7..1.8>
COLOR: <R,G,B>
STYLE: <none|blade|axe|spear|mg|orbit|cactus|lightwing|shackles|zone>
RULE: trig=<ON_START|EVERY|ON_WALL|ON_HIT|ON_HURT|ON_KILL|WHEN> act=<PROJ|LASER|ULTRA_BEAM|BLACK_HOLE|WALL_BARRIER|GRAVITY_FLIP|TIME_SCALE|TELEPORT|DASH|INVERT_VEL|STUN|SLOW|POISON|FREEZE_PROJ|EXPLODE|SHOCKWAVE|SPAWN_MINION|SPAWN_TURRET|HAZARD|PULL|PUSH|HEAL|DAMAGE|STEAL_HP|STEAL_ABILITY|ADD_STAT|SET_VAR> [parametri]

Parametri: cond="..." int="..." amt="..." dur="..." cnt="..." x="..." y="..." ang="..." spd="..." rad="..." w="..." h="..." target=nearest|all|self|behind str="..." var=0..5 bnc=0..6 home=0|1 pierce=0|1 once=0|1 track=0|1
Variabili: hp maxhp hppct dmg speed r x y vx vy ehp ex ey dist angle time bounces hits v0..v5 pi rand sin cos abs sqrt min max

ESEMPIO:
CHAT: Lancia 3 laser rimbalzanti ogni 2.5s e apre un buco nero sotto il 40% di vita.
NAME: Palla Vuoto
RARITY: ULTRA
HP: 145
DMG: 0
SPEED: 1.15
SIZE: 1.15
COLOR: 168,85,247
STYLE: orbit
RULE: trig=EVERY act=LASER int="2.5" amt="9" cnt="3" ang="angle" bnc="2"
RULE: trig=WHEN act=BLACK_HOLE cond="hppct<40" x="ex" y="ey" dur="3" rad="3.2" amt="5" spd="13" once="1"
)";

static std::string RunOnce(llama_model* model, const std::string& prompt, float temp, unsigned seed) {
    const llama_vocab* vocab = llama_model_get_vocab(model);
    int n_p = -llama_tokenize(vocab, prompt.c_str(), (int)prompt.size(), nullptr, 0, true, true);
    if (n_p <= 0) return "";
    std::vector<llama_token> tokens(n_p);
    if (llama_tokenize(vocab, prompt.c_str(), (int)prompt.size(), tokens.data(), n_p, true, true) < 0) return "";

    llama_context_params cp = llama_context_default_params();
    int hc = (int)std::thread::hardware_concurrency();
    int nt = std::max(2, std::min(6, hc > 0 ? hc / 2 : 4));
    cp.n_ctx = 1536;
    cp.n_batch = 512;
    cp.n_threads = nt;
    cp.n_threads_batch = nt;

    llama_context* ctx = llama_init_from_model(model, cp);
    if (!ctx) return "";

    llama_sampler_chain_params sp = llama_sampler_chain_default_params();
    llama_sampler* smpl = llama_sampler_chain_init(sp);
    llama_sampler_chain_add(smpl, llama_sampler_init_top_k(40));
    llama_sampler_chain_add(smpl, llama_sampler_init_top_p(0.90f, 1));
    llama_sampler_chain_add(smpl, llama_sampler_init_temp(temp));
    llama_sampler_chain_add(smpl, llama_sampler_init_dist(seed));

    bool okDecode = true;
    for (int off = 0; off < (int)tokens.size(); off += (int)cp.n_batch) {
        if (g_cancel.load()) { okDecode = false; break; }
        int chunk = std::min((int)cp.n_batch, (int)tokens.size() - off);
        llama_batch b = llama_batch_get_one(tokens.data() + off, chunk);
        if (llama_decode(ctx, b) != 0) { okDecode = false; break; }
    }

    std::string out = "CHAT: ";
    { std::lock_guard<std::mutex> lk(g_streamMx); g_stream = out; }

    if (okDecode) {
        char buf[128];
        for (int step = 0; step < 180; step++) {
            if (g_cancel.load()) break;
            llama_token id = llama_sampler_sample(smpl, ctx, -1);
            if (llama_vocab_is_eog(vocab, id)) break;
            int n = llama_token_to_piece(vocab, id, buf, sizeof(buf), 0, false);
            if (n > 0) {
                out.append(buf, n);
                { std::lock_guard<std::mutex> lk(g_streamMx); g_stream = out; }
            }
            if (out.find("RULE:") != std::string::npos && out.size() > 80 && out.rfind("\n\n") == out.size() - 2) break;
            llama_batch nx = llama_batch_get_one(&id, 1);
            if (llama_decode(ctx, nx) != 0) break;
        }
    }
    llama_sampler_free(smpl);
    llama_free(ctx);
    return out;
}

AiResult LocalLlmGenerate(const std::vector<ChatTurn>& history, const std::string& curScript) {
    AiResult R;
    g_cancel.store(false);
    { std::lock_guard<std::mutex> lk(g_streamMx); g_stream = "CHAT: Preparo il modello locale..."; }

    std::string path = ModelPath();
    if (!FileValid(path)) {
        if (!ExtractModelIfAndroid()) {
            R.error = "Modello AI locale (model.gguf) non presente.";
            return R;
        }
        path = ModelPath();
    }

    llama_model* model = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_llmMx);
        if (!g_backendInited) {
            llama_log_set([](ggml_log_level, const char*, void*) {}, nullptr);
            llama_backend_init();
            g_backendInited = true;
        }
        if (!g_model) {
            { std::lock_guard<std::mutex> slk(g_streamMx); g_stream = "CHAT: Carico Qwen2.5-0.5B in memoria..."; }
            llama_model_params mp = llama_model_default_params();
            mp.use_mmap = true;
            g_model = llama_model_load_from_file(path.c_str(), mp);
        }
        model = g_model;
    }
    if (!model) {
        R.error = "Impossibile caricare il modello GGUF (RAM insufficiente o file corrotto).";
        return R;
    }

    std::string userMsg;
    for (auto it = history.rbegin(); it != history.rend(); ++it) if (it->isUser && !it->text.empty()) { userMsg = it->text; break; }
    if (userMsg.empty()) { R.error = "Scrivi cosa deve fare la palla."; return R; }

    std::string sys = kLocalSysPrompt;
    if (!curScript.empty()) sys += "\nPALLA ATTUALE DA MODIFICARE:\n" + curScript + "\n";

    std::string prompt = "<|im_start|>system\n" + sys + "<|im_end|>\n<|im_start|>user\n" + userMsg + "<|im_end|>\n<|im_start|>assistant\nCHAT: ";
    std::string raw = RunOnce(model, prompt, 0.55f, 42u);
    if (g_cancel.load()) { R.cancelled = true; R.error = "Annullato"; return R; }

    ParsedBallScript ps = ParseAIScript(raw);
    if (!ps.ok) {
        raw = RunOnce(model, prompt, 0.20f, 1337u);
        if (g_cancel.load()) { R.cancelled = true; R.error = "Annullato"; return R; }
        ps = ParseAIScript(raw);
    }

    if (ps.ok) {
        R.ok = true;
        R.text = raw;
        R.model = "Qwen2.5-0.5B (Offline)";
        return R;
    }
    // Paracadute: se il modello piccolo non ha prodotto righe RULE valide, usa il generatore istantaneo
    return LocalAiGenerate(history, curScript);
}