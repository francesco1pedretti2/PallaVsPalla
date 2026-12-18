#include "ai_client.hpp"
#include "local_llm.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <cstdio>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <thread>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>
#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif
#elif defined(__ANDROID__)
#include "raymob.h"
#include <jni.h>
#endif

static void AppendU16(std::string& o, unsigned v) { char b[8]; std::snprintf(b, sizeof(b), "\\u%04x", v & 0xFFFF); o += b; }
static std::string JsonEscapeAscii(const std::string& s) {
    std::string out; out.reserve(s.size() + 16);
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) {
            if (c == '"') out += "\\\""; else if (c == '\\') out += "\\\\"; else if (c == '\n') out += "\\n";
            else if (c == '\r') {} else if (c == '\t') out += "\\t"; else if (c < 32) {} else out.push_back((char)c);
            i++; continue;
        }
        int n = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : (c >= 0xC0) ? 2 : 0;
        if (n == 0 || i + n > s.size()) { out += "?"; i++; continue; }
        unsigned cp = (n == 2) ? (c & 0x1F) : (n == 3) ? (c & 0x0F) : (c & 0x07);
        bool bad = false;
        for (int k = 1; k < n; k++) { unsigned char cc = (unsigned char)s[i + k]; if ((cc & 0xC0) != 0x80) { bad = true; break; } cp = (cp << 6) | (cc & 0x3F); }
        if (bad) { out += "?"; i++; continue; }
        i += n;
        if (cp >= 0x10000) { cp -= 0x10000; AppendU16(out, 0xD800 + (cp >> 10)); AppendU16(out, 0xDC00 + (cp & 0x3FF)); }
        else AppendU16(out, cp);
    }
    return out;
}

struct JV {
    enum T { Null, Bool, Num, Str, Arr, Obj } t = Null;
    bool b = false; double n = 0; std::string s;
    std::vector<JV> a; std::vector<std::pair<std::string, JV>> o;
    const JV* Get(const char* k) const { if (t != Obj) return nullptr; for (const auto& kv : o) if (kv.first == k) return &kv.second; return nullptr; }
};
static void AppendUtf8(std::string& o, unsigned cp) {
    if (cp < 0x80) o.push_back((char)cp);
    else if (cp < 0x800) { o.push_back((char)(0xC0 | (cp >> 6))); o.push_back((char)(0x80 | (cp & 0x3F))); }
    else if (cp < 0x10000) { o.push_back((char)(0xE0 | (cp >> 12))); o.push_back((char)(0x80 | ((cp >> 6) & 0x3F))); o.push_back((char)(0x80 | (cp & 0x3F))); }
    else { o.push_back((char)(0xF0 | (cp >> 18))); o.push_back((char)(0x80 | ((cp >> 12) & 0x3F))); o.push_back((char)(0x80 | ((cp >> 6) & 0x3F))); o.push_back((char)(0x80 | (cp & 0x3F))); }
}
struct JParser {
    const char* p; const char* e; bool fail = false;
    void ws() { while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++; }
    bool lit(const char* w) { size_t n = std::strlen(w); if ((size_t)(e - p) >= n && std::strncmp(p, w, n) == 0) { p += n; return true; } return false; }
    unsigned hex4() { unsigned v = 0; for (int i = 0; i < 4; i++) { if (p >= e) { fail = true; return 0; } char c = *p++; v <<= 4; if (c >= '0' && c <= '9') v |= c - '0'; else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10; else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10; else { fail = true; return 0; } } return v; }
    bool str(std::string& out) {
        if (p >= e || *p != '"') { fail = true; return false; } p++;
        while (p < e && *p != '"') {
            if (*p == '\\') {
                p++; if (p >= e) { fail = true; return false; } char c = *p++;
                switch (c) {
                    case 'n': out.push_back('\n'); break; case 't': out.push_back('\t'); break; case 'r': break;
                    case 'b': case 'f': break; case '/': out.push_back('/'); break; case '"': out.push_back('"'); break; case '\\': out.push_back('\\'); break;
                    case 'u': { unsigned cp = hex4(); if (cp >= 0xD800 && cp < 0xDC00 && (e - p) >= 6 && p[0] == '\\' && p[1] == 'u') { p += 2; unsigned lo = hex4(); if (lo >= 0xDC00 && lo < 0xE000) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); } AppendUtf8(out, cp); break; }
                    default: out.push_back(c);
                }
            } else out.push_back(*p++);
        }
        if (p >= e) { fail = true; return false; } p++; return true;
    }
    bool val(JV& v, int depth) {
        if (depth > 40) { fail = true; return false; }
        ws(); if (p >= e) { fail = true; return false; }
        if (*p == '{') {
            p++; v.t = JV::Obj; ws(); if (p < e && *p == '}') { p++; return true; }
            while (!fail) {
                ws(); std::string k; if (!str(k)) return false; ws(); if (p >= e || *p != ':') { fail = true; return false; } p++;
                JV c; if (!val(c, depth + 1)) return false; v.o.push_back({ k, std::move(c) }); ws();
                if (p < e && *p == ',') { p++; continue; } if (p < e && *p == '}') { p++; return true; } fail = true; return false;
            }
            return false;
        }
        if (*p == '[') {
            p++; v.t = JV::Arr; ws(); if (p < e && *p == ']') { p++; return true; }
            while (!fail) {
                JV c; if (!val(c, depth + 1)) return false; v.a.push_back(std::move(c)); ws();
                if (p < e && *p == ',') { p++; continue; } if (p < e && *p == ']') { p++; return true; } fail = true; return false;
            }
            return false;
        }
        if (*p == '"') { v.t = JV::Str; return str(v.s); }
        if (lit("true")) { v.t = JV::Bool; v.b = true; return true; }
        if (lit("false")) { v.t = JV::Bool; v.b = false; return true; }
        if (lit("null")) { v.t = JV::Null; return true; }
        char* endp = nullptr; double d = std::strtod(p, &endp);
        if (endp == p) { fail = true; return false; } p = endp; v.t = JV::Num; v.n = d; return true;
    }
};
static bool ParseJson(const std::string& s, JV& out) { JParser jp{ s.data(), s.data() + s.size() }; bool ok = jp.val(out, 0); return ok && !jp.fail; }

static bool KeyCh(char c) { return std::isalnum((unsigned char)c) || c == '_' || c == '-' || c == '.'; }
std::string SanitizeApiKey(const std::string& raw) {
    std::vector<std::string> toks; std::string cur;
    for (char c : raw) { if (KeyCh(c)) cur.push_back(c); else { if (!cur.empty()) toks.push_back(cur); cur.clear(); } }
    if (!cur.empty()) toks.push_back(cur);
    std::string best; for (const auto& t : toks) if (t.size() > best.size()) best = t;
    return best;
}

struct HttpResp { int status = 0; std::string body, err; };
static const char* kHost = "generativelanguage.googleapis.com";
static std::atomic<bool> g_cancel{false};
static std::atomic<int> g_mode{1}; // 0=Gemini Lite, 1=Gemini Flash, 2=Locale 0ms, 3=Qwen 0.5B

#ifdef _WIN32
static HINTERNET WinSession() {
    static std::mutex mx; static HINTERNET s = nullptr; std::lock_guard<std::mutex> lk(mx);
    if (!s) {
        s = WinHttpOpen(L"PallaVsPalla/3.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!s) s = WinHttpOpen(L"PallaVsPalla/3.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (s) {
            WinHttpSetTimeouts(s, 8000, 8000, 15000, 28000);
#ifdef WINHTTP_OPTION_DECOMPRESSION
            DWORD dec = 3; WinHttpSetOption(s, WINHTTP_OPTION_DECOMPRESSION, &dec, sizeof(dec));
#endif
        }
    }
    return s;
}
static HttpResp HttpCallWin(HINTERNET hS, const char* method, const std::string& path, const std::string& key, const std::string& body) {
    HttpResp r;
    std::wstring wHost(kHost, kHost + std::strlen(kHost)), wPath(path.begin(), path.end()), wMethod(method, method + std::strlen(method));
    HINTERNET hC = WinHttpConnect(hS, wHost.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hC) { r.err = "connessione fallita"; return r; }
    HINTERNET hR = WinHttpOpenRequest(hC, wMethod.c_str(), wPath.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!hR) { r.err = "richiesta non creata"; WinHttpCloseHandle(hC); return r; }
    std::wstring hdr = L"Content-Type: application/json\r\nx-goog-api-key: " + std::wstring(key.begin(), key.end()) + L"\r\n";
    BOOL ok = WinHttpSendRequest(hR, hdr.c_str(), (DWORD)-1L, body.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)body.data(), (DWORD)body.size(), (DWORD)body.size(), 0)
              && WinHttpReceiveResponse(hR, nullptr);
    if (!ok) {
        DWORD ec = GetLastError(); char b[96];
        std::snprintf(b, sizeof(b), "WinHTTP %lu%s", (unsigned long)ec, ec == 12002 ? " (timeout)" : (ec == 12007 || ec == 12029) ? " (DNS/rete)" : "");
        r.err = b;
    } else {
        DWORD code = 0, sz = sizeof(code);
        WinHttpQueryHeaders(hR, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz, WINHTTP_NO_HEADER_INDEX);
        r.status = (int)code; DWORD avail = 0;
        while (WinHttpQueryDataAvailable(hR, &avail) && avail > 0) {
            if (g_cancel.load()) { r.err = "annullato"; break; }
            std::string chunk(avail, '\0'); DWORD rd = 0;
            if (!WinHttpReadData(hR, &chunk[0], avail, &rd) || rd == 0) break;
            r.body.append(chunk.data(), rd);
        }
    }
    WinHttpCloseHandle(hR); WinHttpCloseHandle(hC);
    return r;
}
static HttpResp HttpCallPlat(const char* method, const std::string& path, const std::string& key, const std::string& body) {
    HINTERNET hS = WinSession();
    if (!hS) { HttpResp r; r.err = "WinHTTP non disponibile"; return r; }
    HttpResp r = HttpCallWin(hS, method, path, key, body);
    if (r.status == 0 && !g_cancel.load()) {
        static std::mutex dmx; static HINTERNET hDirect = nullptr;
        { std::lock_guard<std::mutex> lk(dmx); if (!hDirect) { hDirect = WinHttpOpen(L"PallaVsPalla/3.0", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0); if (hDirect) WinHttpSetTimeouts(hDirect, 8000, 8000, 15000, 28000); } }
        if (hDirect) { HttpResp r2 = HttpCallWin(hDirect, method, path, key, body); if (r2.status != 0) return r2; }
    }
    return r;
}
#elif defined(__ANDROID__)
static bool JvmEnv(JNIEnv*& env, bool& att, struct android_app*& app) {
    app = GetAndroidApp(); att = false; env = nullptr;
    if (!app || !app->activity || !app->activity->vm) return false;
    if (app->activity->vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK) { if (app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return false; att = true; }
    return true;
}
static std::string JavaStaticString(const char* name) {
    JNIEnv* env; bool att; struct android_app* app; std::string out; if (!JvmEnv(env, att, app)) return out;
    jclass cls = env->GetObjectClass(app->activity->clazz); jmethodID mid = env->GetStaticMethodID(cls, name, "()Ljava/lang/String;");
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (mid) { jstring js = (jstring)env->CallStaticObjectMethod(cls, mid); if (env->ExceptionCheck()) env->ExceptionClear(); if (js) { const char* u = env->GetStringUTFChars(js, nullptr); if (u) { out = u; env->ReleaseStringUTFChars(js, u); } env->DeleteLocalRef(js); } }
    env->DeleteLocalRef(cls); if (att) app->activity->vm->DetachCurrentThread(); return out;
}
static HttpResp HttpCallPlat(const char* method, const std::string& path, const std::string& key, const std::string& body) {
    HttpResp r; JNIEnv* env; bool att; struct android_app* app;
    if (!JvmEnv(env, att, app)) { r.err = "JVM non attiva"; return r; }
    jclass cls = env->GetObjectClass(app->activity->clazz);
    jmethodID mid = env->GetStaticMethodID(cls, "callHttp", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (!mid) { r.err = "metodo Java mancante"; }
    else {
        std::string url = std::string("https://") + kHost + path;
        jstring jm = env->NewStringUTF(method), ju = env->NewStringUTF(url.c_str()), jk = env->NewStringUTF(key.c_str()), jb = env->NewStringUTF(body.c_str());
        jstring jr = (jstring)env->CallStaticObjectMethod(cls, mid, jm, ju, jk, jb);
        if (env->ExceptionCheck()) { env->ExceptionClear(); r.err = "eccezione Java"; }
        else if (jr) {
            const char* u = env->GetStringUTFChars(jr, nullptr);
            if (u) {
                std::string raw = u; env->ReleaseStringUTFChars(jr, u); size_t nl = raw.find('\n');
                if (nl != std::string::npos) { r.status = std::atoi(raw.substr(0, nl).c_str()); r.body = raw.substr(nl + 1); } else r.err = "risposta non valida";
                if (r.status == 0 && r.err.empty()) r.err = r.body.empty() ? "nessuna risposta" : r.body.substr(0, 140);
            }
            env->DeleteLocalRef(jr);
        }
        env->DeleteLocalRef(jm); env->DeleteLocalRef(ju); env->DeleteLocalRef(jk); env->DeleteLocalRef(jb);
    }
    env->DeleteLocalRef(cls); if (att) app->activity->vm->DetachCurrentThread();
    return r;
}
#else
static HttpResp HttpCallPlat(const char*, const std::string&, const std::string&, const std::string&) { HttpResp r; r.err = "piattaforma non supportata"; return r; }
#endif

std::string AiStreamPartial() { return (g_mode.load() == 3) ? LocalLlmStreamPartial() : ""; }
void AiCancel() { g_cancel.store(true); LocalLlmCancel(); }
void AiBeginRequest() { g_cancel.store(false); }
void AiForgetModel();
void AiSetMode(int m) { m = m < 0 ? 0 : (m > 3 ? 3 : m); int prev = g_mode.exchange(m); if (prev != m && m < 2) AiForgetModel(); }
int AiGetMode() { return g_mode.load(); }

static std::string g_model;
static std::mutex g_modelMx;
void AiForgetModel() { std::lock_guard<std::mutex> lk(g_modelMx); g_model.clear(); }
void AiSetModel(const std::string& m) { std::lock_guard<std::mutex> lk(g_modelMx); g_model = m; }
std::string AiGetModel() { std::lock_guard<std::mutex> lk(g_modelMx); return g_model; }

static std::string Lower(std::string s) { for (char& c : s) c = (char)std::tolower((unsigned char)c); return s; }
static bool Has(const std::string& s, const char* w) { return s.find(w) != std::string::npos; }

static std::string ErrMsg(const std::string& body) {
    JV root; if (ParseJson(body, root)) { const JV* e = root.Get("error"); if (e) { const JV* m = e->Get("message"); if (m && m->t == JV::Str) return m->s.substr(0, 260); } }
    std::string t = body.substr(0, 160); for (char& c : t) if (c == '\n' || c == '\r') c = ' '; return t;
}

static std::vector<std::string> RankModels(const JV& root, int mode) {
    struct C { std::string name; double score; };
    std::vector<C> list;
    const JV* models = root.Get("models");
    if (models && models->t == JV::Arr) for (const JV& m : models->a) {
        const JV* nm = m.Get("name"); if (!nm || nm->t != JV::Str) continue;
        std::string name = nm->s; if (name.rfind("models/", 0) == 0) name = name.substr(7);
        std::string low = Lower(name);
        if (low.rfind("gemini-", 0) != 0 || (!Has(low, "flash") && !Has(low, "helium"))) continue;
        static const char* bad[] = { "image", "tts", "live", "audio", "embedding", "robotics", "native", "computer", "imagen", "veo", "vision", "learnlm", "thinking" };
        bool skip = false; for (const char* b : bad) if (Has(low, b)) skip = true; if (skip) continue;
        const JV* meth = m.Get("supportedGenerationMethods"); bool gen = false;
        if (meth && meth->t == JV::Arr) for (const JV& x : meth->a) if (x.t == JV::Str && x.s == "generateContent") gen = true;
        if (!gen) continue;
        bool lite = Has(low, "lite"), preview = Has(low, "preview") || Has(low, "exp"), alias = Has(low, "latest");
        double ver = 0; if (low.size() > 7 && std::isdigit((unsigned char)low[7])) ver = std::atof(low.c_str() + 7);
        double base = alias ? (lite ? 35.0 : 1000.0) : (lite ? (preview ? 20.0 : 40.0) : (preview ? 60.0 : 100.0));
        double score = base + ver * 10.0; if (mode == 0 && lite) score += 1100.0;
        list.push_back({ name, score });
    }
    std::sort(list.begin(), list.end(), [](const C& a, const C& b) { return a.score > b.score; });
    std::vector<std::string> out; for (const auto& c : list) { if (out.size() >= 6) break; out.push_back(c.name); }
    return out;
}

static std::string NetErrText(const std::string& err) {
    std::string l = Lower(err), head = "Connessione a Gemini non riuscita";
    if (Has(l, "unknownhost") || Has(l, "unable to resolve") || Has(l, "nodename") || Has(l, "12007")) head = "Impossibile risolvere il server Gemini (DNS)";
    else if (Has(l, "timeout") || Has(l, "timed out") || Has(l, "12002")) head = "Gemini non ha risposto in tempo (timeout)";
    else if (Has(l, "ssl") || Has(l, "certificate") || Has(l, "handshake") || Has(l, "trust")) head = "Errore certificato/TLS (verifica data e ora)";
    else if (Has(l, "reset") || Has(l, "broken pipe") || Has(l, "eof") || Has(l, "closed")) head = "Connessione interrotta dalla rete";
    return head + " [" + err.substr(0, 110) + "]. Passa a 'Modo: Locale 0ms' in alto per creare subito offline!";
}

static std::string AuthMessage(int status, const std::string& msg) {
    if (status == 400 && (Has(Lower(msg), "api key") || Has(Lower(msg), "api_key"))) return "La API Key non è valida. Controlla di averla copiata per intero da aistudio.google.com/apikey.";
    if (status == 401) return "La API Key è stata rifiutata (401). Creane una nuova su aistudio.google.com/apikey.";
    return "La API Key non ha i permessi necessari (403): " + msg;
}

static bool DiscoverModels(const std::string& key, AiResult& R, std::vector<std::string>& out) {
    HttpResp h = HttpCallPlat("GET", "/v1beta/models?pageSize=100", key, "");
    R.status = h.status;
    if (h.status == 0) { R.error = NetErrText(h.err); return false; }
    if (h.status == 200) { JV root; if (ParseJson(h.body, root)) out = RankModels(root, g_mode.load()); return true; }
    std::string msg = ErrMsg(h.body);
    if (h.status == 400 || h.status == 401 || h.status == 403) { R.keyProblem = true; R.error = AuthMessage(h.status, msg); return false; }
    R.error = "Errore Gemini (HTTP " + std::to_string(h.status) + "): " + msg; return false;
}

static const char* kPromptA = R"PROMPT(Sei l'AI Creator di "Palla VS Palla 3D": arena 14x14 (x,y da -7 a +7).
Rispondi SOLO con queste righe pure (niente markdown, niente ```):
CHAT: <1 frase in italiano>
NAME: <nome max 24 char>
RARITY: <RARO|SUPER RARO|EPICO|MITICO|LEGGENDARIO|ULTRA>
HP: <50..2000>
DMG: <0..500>
SPEED: <0.2..5.0>
SIZE: <0.3..3.5>
REGEN: <0..200>
SHIELD: <0..5000>
REFLECT: <0..500>
LIFESTEAL: <0..200>
CONTACT: <0=auto|1=si|2=no>
COLOR: <R,G,B>
ACCENT: <R,G,B>
PATTERN: <0..4>
TRAIL: <0..5>
STYLE: <none|blade|axe|spear|mg|orbit|cactus|lightwing|shackles|zone|crown|halo|horns|shield_ring|saw|staff|snake>
RULE: trig=<TRIG> act=<ACT> [parametri]   (1..20 righe)

TRIG: ON_START | EVERY | ON_FRAME | ON_WALL | ON_HIT | ON_HURT | ON_KILL | WHEN | ON_PROJ_HIT | ON_SHIELD_BREAK.
Parametri RULE: cond int amt dur cnt x y ang spd rad w h target str var bnc rep home pierce once track ign.
)PROMPT";

static const char* kPromptB = R"PROMPT(ACT: PROJ(cnt,ang,spd,amt,rad,bnc,home,pierce,str=hook|poison|heal) | HOMING_MISSILE(cnt,amt,spd,rad) | LASER(cnt,ang,amt,bnc) | CHAIN_LIGHTNING(cnt,amt,dur) | ULTRA_BEAM(dur,amt,bnc,track) | METEOR(cnt,amt,rad,x,y) | BLACK_HOLE(x,y,dur,rad,amt,spd) | WALL_BARRIER(x,y,w,h,dur,bnc) | GRAVITY_FLIP(x,y,dur,target) | TIME_SCALE(amt,dur,target) | TELEPORT(x,y,target=behind) | SWAP_POS | DASH(ang,spd) | INVERT_VEL(target=self|enemy) | STUN(dur) | SLOW(dur) | CONFUSE(dur) | POISON(amt,dur) | DAMAGE(amt,target=all,ign) | HEAL(amt) | CLEANSE_HEAL(amt) | STEAL_HP(amt) | VAMPIRIC_AURA(amt,rad) | SHIELD_BURST(amt,rad) | STEAL_ABILITY(once=1) | EXPLODE(amt,rad) | SHOCKWAVE(amt,rad) | FREEZE_PROJ | SPAWN_MINION(cnt,amt) | MIRROR_CLONE(cnt,amt) | SPAWN_TURRET(amt,dur) | HAZARD(str=web|darkweb|frost|acid|shackle|dice|spike|pspike|bomb|icebomb|rail|cannon|grave|slime,x,y,rad,dur,amt) | PULL(spd) | PUSH(spd) | MAGNET_FIELD(rad,spd) | ORBIT_SAW(cnt) | GIANT_MODE(amt,dur,rad) | SET_POS(x,y) | SET_VEL(x,y) | DRAW_FX(str) | SET_VAR(var=0..5,amt) | ADD_STAT(str=hp|maxhp|dmg|speed|r|blades|shield|regen|reflect,amt).
Vars: hp maxhp hppct dmg speed r x y vx vy blades shield ehp emaxhp ehppct ex ey evx evy er dist angle time bounces hits hurts i v0..v5 pi rand sin cos abs sqrt min max clamp.
)PROMPT";

static std::string BuildBody(const std::vector<std::pair<bool, std::string>>& turns, const std::string& curScript, int think) {
    std::string sys = std::string(kPromptA) + kPromptB;
    if (!curScript.empty()) sys += "\nPALLA ATTUALE:\n" + curScript + "\n";
    std::string b = "{\"systemInstruction\":{\"parts\":[{\"text\":\"" + JsonEscapeAscii(sys) + "\"}]},\"contents\":[";
    for (size_t i = 0; i < turns.size(); i++) {
        if (i) b += ",";
        b += std::string("{\"role\":\"") + (turns[i].first ? "user" : "model") + "\",\"parts\":[{\"text\":\"" + JsonEscapeAscii(turns[i].second) + "\"}]}";
    }
    b += std::string("],\"generationConfig\":{\"temperature\":0.75,\"maxOutputTokens\":") + (think == 0 ? "2048" : "1536");
    switch (think) {
        case 1: b += ",\"thinkingConfig\":{\"thinkingBudget\":0}"; break;
        case 2: b += ",\"thinkingConfig\":{\"thinkingLevel\":\"minimal\"}"; break;
        case 3: b += ",\"thinkingConfig\":{\"thinkingLevel\":\"low\"}"; break;
        default: break;
    }
    return b + "}}";
}

static std::vector<int> ThinkOrder(const std::string& model, int mode) {
    (void)mode;
    std::string l = Lower(model);
    if (l.rfind("gemini-2.5", 0) == 0) return { 1, 0 };
    if (Has(l, "3.5-flash-lite") || Has(l, "lite") || Has(l, "helium") || Has(l, "3.6")) return { 2, 3, 0 };
    if (Has(l, "3.7") || Has(l, "3.8")) return { 3, 0 };
    return { 3, 2, 0 };
}
static bool ThinkErr(const std::string& msg) {
    std::string l = Lower(msg);
    return Has(l, "think") || Has(l, "budget") || Has(l, "level") || Has(l, "unknown name") || Has(l, "unsupported") || Has(l, "invalid json") || Has(l, "not supported");
}
static std::map<std::string, int> g_thinkOk;

static bool ExtractReply(const std::string& body, std::string& text, std::string& whyEmpty) {
    JV root; if (!ParseJson(body, root)) { whyEmpty = "risposta JSON non leggibile"; return false; }
    const JV* pf = root.Get("promptFeedback");
    if (pf) { const JV* br = pf->Get("blockReason"); if (br && br->t == JV::Str) { whyEmpty = "richiesta bloccata da Gemini (" + br->s + ")"; return false; } }
    const JV* cands = root.Get("candidates");
    if (!cands || cands->t != JV::Arr || cands->a.empty()) { whyEmpty = "nessuna risposta dal modello"; return false; }
    const JV& c0 = cands->a[0];
    const JV* content = c0.Get("content"); const JV* parts = content ? content->Get("parts") : nullptr;
    if (parts && parts->t == JV::Arr) for (const JV& p : parts->a) {
        const JV* th = p.Get("thought"); if (th && th->t == JV::Bool && th->b) continue;
        const JV* t = p.Get("text"); if (t && t->t == JV::Str) text += t->s;
    }
    if (text.empty()) { const JV* fr = c0.Get("finishReason"); whyEmpty = std::string("risposta vuota") + ((fr && fr->t == JV::Str) ? " (" + fr->s + ")" : ""); return false; }
    return true;
}

static void SleepMs(int ms) { for (int t = 0; t < ms && !g_cancel.load(); t += 50) std::this_thread::sleep_for(std::chrono::milliseconds(50)); }

// ============================================================================
//  Motore AI Locale Istantaneo (0ms, zero rete, tutte le 42 azioni)
// ============================================================================
static std::string StripAccents(std::string s) {
    std::string o;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        if (c == 0xC3 && i + 1 < s.size()) {
            unsigned char d = (unsigned char)s[i + 1]; char rep = 'a';
            if (d == 0xA0 || d == 0xA1 || d == 0x80 || d == 0x81) rep = 'a';
            else if (d == 0xA8 || d == 0xA9 || d == 0x88 || d == 0x89) rep = 'e';
            else if (d == 0xAC || d == 0xAD || d == 0x8C || d == 0x8D) rep = 'i';
            else if (d == 0xB2 || d == 0xB3 || d == 0x92 || d == 0x93) rep = 'o';
            else if (d == 0xB9 || d == 0xBA || d == 0x99 || d == 0x9A) rep = 'u';
            o.push_back(rep); i += 2; continue;
        }
        o.push_back((char)std::tolower(c)); i++;
    }
    return o;
}
static int ExtractNearNum(const std::string& s, const char* kw, int defVal) {
    size_t p = s.find(kw); if (p == std::string::npos) return defVal;
    size_t a = p > 14 ? p - 14 : 0, b = std::min(s.size(), p + std::strlen(kw) + 14);
    for (size_t i = a; i < b; i++) if (std::isdigit((unsigned char)s[i])) return std::atoi(s.c_str() + i);
    return defVal;
}

AiResult LocalAiGenerate(const std::vector<ChatTurn>& history, const std::string& curScript) {
    AiResult R; std::string prompt;
    for (auto it = history.rbegin(); it != history.rend(); ++it) if (it->isUser && !it->text.empty()) { prompt = it->text; break; }
    if (prompt.empty()) { R.error = "Scrivi cosa deve fare la palla."; return R; }
    std::string l = StripAccents(prompt);
    auto hasAny = [&](std::initializer_list<const char*> ws) { for (const char* w : ws) if (l.find(w) != std::string::npos) return true; return false; };

    bool modify = !curScript.empty() && hasAny({ "aggiung", "piu ", "meno ", "cambia", "modifica", "rendi", "aumenta", "togli", "invece", "rimuov" });
    std::string name = "Palla Cosmica", rar = "EPICO", style = "none", col = "56,189,248", acc = "255,255,255";
    int hp = 100, dmg = 8, shield = 0, reflect = 0, pat = 0, tr = 0, cm = 0; float spd = 1.0f, sz = 1.15f, regen = 0, lifesteal = 0;
    std::vector<std::string> rules;

    if (modify) {
        std::istringstream is(curScript); std::string ln;
        while (std::getline(is, ln)) {
            if (ln.rfind("NAME:", 0) == 0) name = ln.substr(6);
            else if (ln.rfind("RARITY:", 0) == 0) rar = ln.substr(8);
            else if (ln.rfind("HP:", 0) == 0) hp = std::max(50, std::min(2000, std::atoi(ln.c_str() + 3)));
            else if (ln.rfind("DMG:", 0) == 0) dmg = std::atoi(ln.c_str() + 4);
            else if (ln.rfind("SPEED:", 0) == 0) spd = std::strtof(ln.c_str() + 6, nullptr);
            else if (ln.rfind("SIZE:", 0) == 0) sz = std::strtof(ln.c_str() + 5, nullptr);
            else if (ln.rfind("COLOR:", 0) == 0) col = ln.substr(7);
            else if (ln.rfind("ACCENT:", 0) == 0) acc = ln.substr(8);
            else if (ln.rfind("PATTERN:", 0) == 0) pat = std::atoi(ln.c_str() + 8);
            else if (ln.rfind("TRAIL:", 0) == 0) tr = std::atoi(ln.c_str() + 6);
            else if (ln.rfind("CONTACT:", 0) == 0) cm = std::atoi(ln.c_str() + 8);
            else if (ln.rfind("STYLE:", 0) == 0) style = ln.substr(7);
            else if (ln.rfind("SHIELD:", 0) == 0) shield = std::atoi(ln.c_str() + 7);
            else if (ln.rfind("REGEN:", 0) == 0) regen = std::strtof(ln.c_str() + 6, nullptr);
            else if (ln.rfind("REFLECT:", 0) == 0) reflect = std::atoi(ln.c_str() + 8);
            else if (ln.rfind("LIFESTEAL:", 0) == 0) lifesteal = std::strtof(ln.c_str() + 10, nullptr);
            else if (ln.rfind("RULE:", 0) == 0) rules.push_back(ln);
        }
        if (hasAny({ "togli tutt", "rimuovi tutt", "reset" })) rules.clear();
    } else {
        if (hasAny({ "fuoco", "lava", "fiamma", "drago", "sole", "meteor" })) { name = "Palla Fiamma"; col = "249,115,22"; acc = "254,240,138"; tr = 1; style = "zone"; }
        else if (hasAny({ "ghiaccio", "gelo", "neve", "freddo" })) { name = "Palla Glaciale"; col = "125,211,252"; acc = "255,255,255"; tr = 2; style = "orbit"; }
        else if (hasAny({ "nero", "vuoto", "buco", "cosmo", "ombra", "oscur" })) { name = "Palla Singolarita"; col = "168,85,247"; acc = "34,211,238"; tr = 5; pat = 2; style = "orbit"; }
        else if (hasAny({ "tempo", "crono", "dio", "orolog" })) { name = "Palla Crono"; col = "250,204,21"; acc = "56,189,248"; style = "halo"; }
        else if (hasAny({ "fulmin", "tuono", "elettr", "laser", "raggio" })) { name = "Palla Fulmine"; col = "34,211,238"; acc = "255,255,255"; tr = 4; style = "mg"; }
        else if (hasAny({ "veleno", "acido", "ragno", "tossic" })) { name = "Palla Tossica"; col = "132,204,22"; acc = "168,85,247"; style = "cactus"; }
        else if (hasAny({ "vampir", "sangue", "ruba" })) { name = "Palla Scarlatta"; col = "220,38,38"; acc = "255,120,140"; style = "horns"; }
        else if (hasAny({ "luce", "angelo", "ali", "oro", "corona" })) { name = "Palla Angelica"; col = "253,224,71"; acc = "255,255,255"; style = "lightwing"; }
        else if (hasAny({ "lama", "spada", "ascia", "lancia", "sega" })) { name = "Palla Guerriero"; col = "56,189,248"; acc = "226,232,240"; style = "blade"; }
    }

    if (hasAny({ "rosso" })) col = "239,68,68"; else if (hasAny({ "blu", "azzurr" })) col = "59,130,246";
    else if (hasAny({ "verde" })) col = "34,197,94"; else if (hasAny({ "viola" })) col = "168,85,247";
    else if (hasAny({ "giall", "oro" })) col = "245,180,25"; else if (hasAny({ "rosa", "fucsia" })) col = "236,72,153";
    if (hasAny({ "arcobalen" })) tr = 3;

    if (hasAny({ "ultra", "op", "divin", "immort" })) { rar = "ULTRA"; }
    else if (hasAny({ "leggend" })) rar = "LEGGENDARIO";
    else if (hasAny({ "mitic" })) rar = "MITICO";
    else if (hasAny({ "raro" })) rar = "RARO";

    int nHp = ExtractNearNum(l, "vita", -1); if (nHp < 0) nHp = ExtractNearNum(l, "hp", -1);
    if (nHp >= 50) hp = std::min(2000, nHp);
    int nDmg = ExtractNearNum(l, "danno", -1); if (nDmg < 0) nDmg = ExtractNearNum(l, "dmg", -1);
    if (nDmg >= 0) dmg = std::min(500, nDmg);
    if (hasAny({ "piu veloce", "veloce", "rapida", "turbo" })) spd = std::min(4.5f, spd + 0.4f);
    if (hasAny({ "lenta" })) spd = std::max(0.35f, spd - 0.3f);
    if (hasAny({ "grossa", "gigante", "grande", "enorme" })) sz = std::min(2.6f, sz + 0.4f);
    if (hasAny({ "piccola", "minuscol" })) sz = std::max(0.45f, sz - 0.35f);
    if (hasAny({ "scudo", "barriera" })) shield = std::max(shield, ExtractNearNum(l, "scudo", 60));
    if (hasAny({ "rigenera", "regen" })) regen = std::max(regen, (float)ExtractNearNum(l, "rigener", 5));
    if (hasAny({ "riflett", "spine" })) reflect = std::max(reflect, 4);
    if (hasAny({ "rubavita", "lifesteal", "vampir" })) lifesteal = std::max(lifesteal, 45.0f);

    std::string trig = "EVERY";
    if (hasAny({ "sul muro", "muro", "rimbalz" }) && !hasAny({ "laser rimbalz", "proiettili rimbalz" })) trig = "ON_WALL";
    else if (hasAny({ "poca vita", "sta per morire", "sotto" })) trig = "WHEN";
    else if (hasAny({ "colpita", "subisce" })) trig = "ON_HURT";
    else if (hasAny({ "a contatto", "colpisce" })) trig = "ON_HIT";

    if (hasAny({ "buco nero", "buchi neri", "singolarit", "attira" })) { rar = "ULTRA"; rules.push_back("RULE: trig=EVERY act=BLACK_HOLE int=\"6\" amt=\"5\" x=\"ex\" y=\"ey\" dur=\"3\" rad=\"3.2\" spd=\"14\""); }
    if (hasAny({ "ferma il tempo", "ferma tempo", "za warudo", "stop tempo" })) { rar = "ULTRA"; rules.push_back("RULE: trig=WHEN act=TIME_SCALE cond=\"hppct<50\" amt=\"0\" dur=\"2.5\" once=\"1\""); }
    else if (hasAny({ "rallenta il tempo", "tempo lento" })) rules.push_back("RULE: trig=EVERY act=TIME_SCALE int=\"6\" amt=\"0.35\" dur=\"2.5\"");
    if (hasAny({ "raggio continuo", "ultra raggio", "kamehameha", "fascio continuo" })) { rar = "LEGGENDARIO"; rules.push_back("RULE: trig=EVERY act=ULTRA_BEAM int=\"5.5\" amt=\"4\" dur=\"2.5\" bnc=\"1\" track=\"1\""); }
    if (hasAny({ "laser" })) { int cnt = hasAny({ "3", "tre" }) ? 3 : (hasAny({ "5", "cinque" }) ? 5 : 2); int bnc = hasAny({ "rimbalz" }) ? 3 : 1; rules.push_back("RULE: trig=" + trig + " act=LASER int=\"2.0\" amt=\"10\" cnt=\"" + std::to_string(cnt) + "\" ang=\"angle\" bnc=\"" + std::to_string(bnc) + "\""); }
    if (hasAny({ "spara", "proiettil", "raffica", "ventaglio", "frecce", "colpi", "teleguidat", "insegu" })) {
        int cnt = hasAny({ "raffica", "ventaglio", "3", "tre" }) ? 3 : (hasAny({ "5", "cinque" }) ? 5 : 1);
        int bnc = hasAny({ "rimbalz" }) ? 2 : 0; int hm = hasAny({ "teleguidat", "insegu", "ricerca" }) ? 1 : 0;
        rules.push_back("RULE: trig=" + trig + " act=PROJ int=\"1.4\" amt=\"8\" cnt=\"" + std::to_string(cnt) + "\" ang=\"angle\" spd=\"14\" rad=\"0.26\" bnc=\"" + std::to_string(bnc) + "\" home=\"" + std::to_string(hm) + "\"");
    }
    if (hasAny({ "ruba abilita", "copia abilita", "ruba l'abilita" })) { rar = "ULTRA"; rules.push_back("RULE: trig=ON_START act=STEAL_ABILITY once=\"1\""); }
    if (hasAny({ "teletrasport", "dietro" })) rules.push_back("RULE: trig=EVERY act=TELEPORT int=\"4\" target=\"behind\"");
    if (hasAny({ "esplod", "esplos", "bomba" })) rules.push_back("RULE: trig=" + (trig=="EVERY"?"ON_HIT":trig) + " act=EXPLODE amt=\"14\" rad=\"3.2\"");
    if (hasAny({ "onda" })) rules.push_back("RULE: trig=EVERY act=SHOCKWAVE int=\"2.2\" amt=\"11\" rad=\"4.2\"");
    if (hasAny({ "clon", "minion", "evoca" })) rules.push_back("RULE: trig=EVERY act=SPAWN_MINION int=\"7\" cnt=\"2\" amt=\"30\"");
    if (hasAny({ "torrett", "cannon" })) rules.push_back("RULE: trig=EVERY act=SPAWN_TURRET int=\"5\" amt=\"6\" dur=\"6\"");
    if (hasAny({ "muro tempor", "barriera" })) rules.push_back("RULE: trig=EVERY act=WALL_BARRIER int=\"5\" x=\"0\" y=\"0\" w=\"4\" h=\"0.8\" dur=\"3.5\" bnc=\"1\"");
    if (hasAny({ "gravit" })) rules.push_back("RULE: trig=EVERY act=GRAVITY_FLIP int=\"5\" x=\"0\" y=\"10\" dur=\"2.5\"");
    if (hasAny({ "veleno", "avvelen" })) rules.push_back("RULE: trig=ON_HIT act=POISON amt=\"5\" dur=\"4\"");
    if (hasAny({ "stord", "stun", "paralizz" })) rules.push_back("RULE: trig=ON_HIT act=STUN dur=\"1.1\"");
    if (hasAny({ "rallent", "ghiacc", "gelo", "congela" })) rules.push_back("RULE: trig=EVERY act=HAZARD int=\"1.5\" str=\"frost\" x=\"x\" y=\"y\" rad=\"1.2\" dur=\"4\"");
    if (hasAny({ "cura", "guari" })) rules.push_back("RULE: trig=EVERY act=HEAL int=\"3.0\" amt=\"12\"");
    if (hasAny({ "scatt", "dash" })) rules.push_back("RULE: trig=EVERY act=DASH int=\"2.4\" ang=\"angle\" spd=\"18\"");
    if (hasAny({ "lame", "lama", "sega" })) { style = hasAny({ "sega" }) ? "saw" : "blade"; rules.push_back("RULE: trig=ON_START act=ORBIT_SAW cnt=\"3\" once=\"1\""); }
    if (hasAny({ "meteor", "pioggia" })) rules.push_back("RULE: trig=EVERY act=METEOR int=\"3.0\" cnt=\"3\" amt=\"11\" rad=\"2.5\"");
    if (hasAny({ "fulmin", "catena", "saetta" })) rules.push_back("RULE: trig=EVERY act=CHAIN_LIGHTNING int=\"2.6\" cnt=\"3\" amt=\"9\" dur=\"0.6\"");
    if (hasAny({ "missil", "razz" })) rules.push_back("RULE: trig=EVERY act=HOMING_MISSILE int=\"2.0\" cnt=\"2\" amt=\"9\" spd=\"13\" rad=\"2.4\"");
    if (hasAny({ "gigant", "coloss", "trasform" })) rules.push_back("RULE: trig=WHEN act=GIANT_MODE cond=\"hppct<70\" amt=\"6\" dur=\"5\" rad=\"1.5\" once=\"1\"");
    if (hasAny({ "scambi", "swap" })) rules.push_back("RULE: trig=EVERY act=SWAP_POS int=\"4.5\"");
    if (hasAny({ "confond", "confus" })) rules.push_back("RULE: trig=ON_HIT act=CONFUSE dur=\"2.5\"");
    if (hasAny({ "magnet" })) rules.push_back("RULE: trig=EVERY act=MAGNET_FIELD int=\"3.0\" rad=\"5.0\" spd=\"18\"");
    if (hasAny({ "specch", "copia" })) rules.push_back("RULE: trig=EVERY act=MIRROR_CLONE int=\"8.0\" cnt=\"1\" amt=\"40\"");
    if (hasAny({ "purific", "pulis" })) rules.push_back("RULE: trig=EVERY act=CLEANSE_HEAL int=\"4.0\" amt=\"15\"");
    if (hasAny({ "corona" })) style = "crown"; else if (hasAny({ "corna", "demon" })) style = "horns"; else if (hasAny({ "scettro", "mag" })) style = "staff";

    if (rules.empty()) rules.push_back("RULE: trig=EVERY act=PROJ int=\"1.5\" amt=\"8\" cnt=\"2\" ang=\"angle\" spd=\"14\" rad=\"0.25\" bnc=\"1\"");
    while (rules.size() > 30) rules.pop_back();

    std::ostringstream out;
    out << "CHAT: Palla creata in modalità Locale (0ms) con " << rules.size() << " regole!\n"
        << "NAME: " << name << "\nRARITY: " << rar << "\nHP: " << hp << "\nDMG: " << dmg
        << "\nSPEED: " << spd << "\nSIZE: " << sz << "\nCOLOR: " << col << "\nACCENT: " << acc
        << "\nPATTERN: " << pat << "\nTRAIL: " << tr << "\nCONTACT: " << cm << "\nSTYLE: " << style << "\n";
    if (regen > 0) out << "REGEN: " << regen << "\n";
    if (shield > 0) out << "SHIELD: " << shield << "\n";
    if (reflect > 0) out << "REFLECT: " << reflect << "\n";
    if (lifesteal > 0) out << "LIFESTEAL: " << lifesteal << "\n";
    for (const auto& rl : rules) out << rl << "\n";

    R.ok = true; R.text = out.str(); R.model = "Locale (0ms)";
    return R;
}

AiResult GeminiGenerate(const std::string& apiKeyRaw, const std::vector<ChatTurn>& history, const std::string& curScript) {
    if (g_mode.load() == 2) return LocalAiGenerate(history, curScript);
    if (g_mode.load() == 3) {
        if (LocalLlmHasModelFile()) return LocalLlmGenerate(history, curScript);
        return LocalAiGenerate(history, curScript);
    }
    AiResult R; std::string key = SanitizeApiKey(apiKeyRaw);
    if (key.size() < 20) { R.keyProblem = true; R.error = "Manca la API Key (oppure passa a 'Modo: Locale 0ms' in alto per creare gratis offline!)."; return R; }

    std::vector<std::pair<bool, std::string>> turns;
    for (const auto& t : history) {
        if (t.isError || t.text.empty()) continue;
        if (turns.empty() && !t.isUser) continue;
        if (!turns.empty() && turns.back().first == t.isUser) turns.back().second += "\n" + t.text; else turns.push_back({ t.isUser, t.text });
    }
    while (turns.size() > 7) turns.erase(turns.begin());
    while (!turns.empty() && !turns.front().first) turns.erase(turns.begin());
    if (turns.empty() || !turns.back().first) { R.error = "Scrivi prima cosa deve fare la palla."; return R; }

    int mode = g_mode.load();
    std::vector<std::string> cands; bool discovered = false;
    { std::string cached = AiGetModel(); if (!cached.empty()) cands.push_back(cached); }
    if (mode == 0) {
        cands.push_back("gemini-3.5-flash-lite");
        cands.push_back("gemini-helium");
        cands.push_back("gemini-flash-lite-latest");
    } else {
        cands.push_back("gemini-helium");
        cands.push_back("gemini-3.5-flash-lite");
        cands.push_back("gemini-3.8-flash");
        cands.push_back("gemini-3.7-flash");
    }
    std::string lastErr = "nessun modello disponibile"; int attempts = 0;
    auto cancelled = [&]() { if (!g_cancel.load()) return false; R.cancelled = true; R.error = "Annullato"; return true; };

    for (size_t i = 0; i < cands.size() && attempts < 14; i++) {
        const std::string model = cands[i];
        std::vector<int> order = ThinkOrder(model, mode); std::string ck = model + "|" + std::to_string(mode);
        auto okIt = g_thinkOk.find(ck);
        if (okIt != g_thinkOk.end()) { order.erase(std::remove(order.begin(), order.end(), okIt->second), order.end()); order.insert(order.begin(), okIt->second); }
        bool modelDone = false;
        for (size_t vi = 0; vi < order.size() && !modelDone; vi++) {
            int think = order[vi];
            for (int retry = 0; retry < 2; retry++) {
                if (cancelled()) return R;
                attempts++;
                HttpResp h = HttpCallPlat("POST", "/v1beta/models/" + model + ":generateContent", key, BuildBody(turns, curScript, think));
                R.status = h.status; if (cancelled()) return R;
                if (h.status == 0) {
                    lastErr = NetErrText(h.err);
                    if (model == AiGetModel()) AiForgetModel();
                    modelDone = true; break;
                }
                if (h.status == 200) {
                    std::string text, why;
                    if (ExtractReply(h.body, text, why) && !text.empty()) {
                        R.ok = true; R.text = text; R.model = model; AiSetModel(model); g_thinkOk[ck] = think; return R;
                    }
                    if (Has(why, "bloccata")) { R.error = "Gemini: " + why; return R; }
                    lastErr = why.empty() ? "risposta vuota" : why; modelDone = true; break;
                }
                std::string msg = ErrMsg(h.body);
                if (h.status == 400 && (ThinkErr(msg) || think != 0)) break;
                if (h.status == 401 || h.status == 403 || (h.status == 400 && (Has(Lower(msg), "api key") || Has(Lower(msg), "api_key")))) { R.keyProblem = true; R.error = AuthMessage(h.status, msg); return R; }
                lastErr = "HTTP " + std::to_string(h.status) + ": " + msg;
                if (h.status == 404) { if (model == AiGetModel()) AiForgetModel(); modelDone = true; break; }
                if ((h.status == 429 || h.status >= 500) && retry == 0) { SleepMs(700); continue; }
                modelDone = true; break;
            }
        }
        if (i + 1 >= cands.size() && !discovered) {
            discovered = true; std::vector<std::string> found;
            if (!DiscoverModels(key, R, found)) return R;
            for (const auto& f : found) if (std::find(cands.begin(), cands.end(), f) == cands.end()) cands.push_back(f);
        }
    }
    R.error = "Gemini non ha risposto (" + lastErr + ")";
    if (Has(lastErr, "HTTP 429")) R.error = "Limite Gemini raggiunto (429): attendi 1 minuto o usa 'Modo: Locale 0ms'.";
    return R;
}

AiResult GeminiCheckKey(const std::string& apiKeyRaw) {
    AiResult R; std::string key = SanitizeApiKey(apiKeyRaw);
    if (key.size() < 20) { R.keyProblem = true; R.error = "La chiave è troppo corta: incollala per intero."; return R; }
    std::vector<std::string> found;
    if (!DiscoverModels(key, R, found)) return R;
    if (found.empty()) { R.error = "La chiave funziona ma non vedo modelli Gemini Flash disponibili."; return R; }
    R.ok = true; R.model = found[0]; if (AiGetModel().empty()) AiSetModel(found[0]);
    return R;
}

void OpenNativeInputDialog(const std::string& title, const std::string& initialText) {
#ifdef __ANDROID__
    struct android_app* app = GetAndroidApp();
    if (!app || !app->activity || !app->activity->vm) return;
    JNIEnv* env = nullptr; bool att = false;
    if (app->activity->vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK) { if (app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return; att = true; }
    jclass cls = env->GetObjectClass(app->activity->clazz);
    jmethodID mid = env->GetMethodID(cls, "openInputDialog", "(Ljava/lang/String;Ljava/lang/String;)V");
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (mid) {
        std::string safe; for (size_t i = 0; i < initialText.size(); i++) { unsigned char c = (unsigned char)initialText[i]; if (c < 0x80 || c == 0xC2 || c == 0xC3 || (c >= 0x80 && c < 0xC0 && i > 0 && ((unsigned char)initialText[i - 1] == 0xC2 || (unsigned char)initialText[i - 1] == 0xC3))) safe.push_back((char)c); }
        jstring jt = env->NewStringUTF(title.c_str()), ji = env->NewStringUTF(safe.c_str());
        env->CallVoidMethod(app->activity->clazz, mid, jt, ji);
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(jt); env->DeleteLocalRef(ji);
    }
    env->DeleteLocalRef(cls); if (att) app->activity->vm->DetachCurrentThread();
#else
    (void)title; (void)initialText;
#endif
}

bool PollNativeInputDialog(std::string& outText) {
#ifdef __ANDROID__
    struct android_app* app = GetAndroidApp();
    if (!app || !app->activity || !app->activity->vm) return false;
    JNIEnv* env = nullptr; bool att = false;
    if (app->activity->vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK) { if (app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return false; att = true; }
    bool got = false;
    jclass cls = env->GetObjectClass(app->activity->clazz);
    static jmethodID mid = nullptr;
    if (!mid) { mid = env->GetMethodID(cls, "pollInputDialog", "()Ljava/lang/String;"); if (env->ExceptionCheck()) env->ExceptionClear(); }
    if (mid) {
        jstring jr = (jstring)env->CallObjectMethod(app->activity->clazz, mid);
        if (env->ExceptionCheck()) env->ExceptionClear();
        if (jr) { const char* u = env->GetStringUTFChars(jr, nullptr); if (u) { outText = u; got = true; env->ReleaseStringUTFChars(jr, u); } env->DeleteLocalRef(jr); }
    }
    env->DeleteLocalRef(cls); if (att) app->activity->vm->DetachCurrentThread();
    return got;
#else
    (void)outText; return false;
#endif
}

static std::string Utf8Bmp(const std::string& s) {
    std::string o; o.reserve(s.size());
    for (size_t i = 0; i < s.size();) { unsigned char c = (unsigned char)s[i]; size_t n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1; if (n == 4) { i += n; continue; } o.append(s, i, n); i += n; }
    return o;
}
void NativeClipboardSet(const std::string& text) {
#ifdef __ANDROID__
    JNIEnv* env; bool att; struct android_app* app; if (!JvmEnv(env, att, app)) return;
    jclass cls = env->GetObjectClass(app->activity->clazz); jmethodID mid = env->GetMethodID(cls, "setClipboardText", "(Ljava/lang/String;)V");
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (mid) { std::string safe = Utf8Bmp(text); jstring js = env->NewStringUTF(safe.c_str()); env->CallVoidMethod(app->activity->clazz, mid, js); if (env->ExceptionCheck()) env->ExceptionClear(); env->DeleteLocalRef(js); }
    env->DeleteLocalRef(cls); if (att) app->activity->vm->DetachCurrentThread();
#else
    (void)text;
#endif
}
std::string NativeClipboardGet() {
    std::string out;
#ifdef __ANDROID__
    JNIEnv* env; bool att; struct android_app* app; if (!JvmEnv(env, att, app)) return out;
    jclass cls = env->GetObjectClass(app->activity->clazz); jmethodID mid = env->GetMethodID(cls, "getClipboardText", "()Ljava/lang/String;");
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (mid) { jstring js = (jstring)env->CallObjectMethod(app->activity->clazz, mid); if (env->ExceptionCheck()) env->ExceptionClear();
        if (js) { const char* u = env->GetStringUTFChars(js, nullptr); if (u) { out = u; env->ReleaseStringUTFChars(js, u); } env->DeleteLocalRef(js); } }
    env->DeleteLocalRef(cls); if (att) app->activity->vm->DetachCurrentThread();
#endif
    return out;
}

void NativeVibrate(int ms) {
#ifdef __ANDROID__
    JNIEnv* env; bool att; struct android_app* app; if (!JvmEnv(env, att, app)) return;
    jclass cls = env->GetObjectClass(app->activity->clazz); jmethodID mid = env->GetMethodID(cls, "vibrateMs", "(I)V");
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (mid) { env->CallVoidMethod(app->activity->clazz, mid, (jint)ms); if (env->ExceptionCheck()) env->ExceptionClear(); }
    env->DeleteLocalRef(cls); if (att) app->activity->vm->DetachCurrentThread();
#else
    (void)ms;
#endif
}

void NativeSetRefreshRate(float fps) {
#ifdef __ANDROID__
    JNIEnv* env; bool att; struct android_app* app; if (!JvmEnv(env, att, app)) return;
    jclass cls = env->GetObjectClass(app->activity->clazz); jmethodID mid = env->GetMethodID(cls, "setRefreshRate", "(F)V");
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (mid) { env->CallVoidMethod(app->activity->clazz, mid, (jfloat)fps); if (env->ExceptionCheck()) env->ExceptionClear(); }
    env->DeleteLocalRef(cls); if (att) app->activity->vm->DetachCurrentThread();
#else
    (void)fps;
#endif
}

bool NativeOnline() {
#ifdef __ANDROID__
    JNIEnv* env; bool att; struct android_app* app; if (!JvmEnv(env, att, app)) return true; bool res = true;
    jclass cls = env->GetObjectClass(app->activity->clazz); jmethodID mid = env->GetMethodID(cls, "isOnline", "()Z");
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (mid) { res = env->CallBooleanMethod(app->activity->clazz, mid) != JNI_FALSE; if (env->ExceptionCheck()) { env->ExceptionClear(); res = true; } }
    env->DeleteLocalRef(cls); if (att) app->activity->vm->DetachCurrentThread();
    return res;
#else
    return true;
#endif
}
void NativeAiJobStarted() {
#ifdef __ANDROID__
    JNIEnv* env; bool att; struct android_app* app; if (!JvmEnv(env, att, app)) return;
    jclass cls = env->GetObjectClass(app->activity->clazz); jmethodID mid = env->GetMethodID(cls, "aiJobStarted", "()V");
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (mid) { env->CallVoidMethod(app->activity->clazz, mid); if (env->ExceptionCheck()) env->ExceptionClear(); }
    env->DeleteLocalRef(cls); if (att) app->activity->vm->DetachCurrentThread();
#endif
}
void NativeAiJobFinished(const std::string& title, const std::string& text) {
#ifdef __ANDROID__
    JNIEnv* env; bool att; struct android_app* app; if (!JvmEnv(env, att, app)) return;
    jclass cls = env->GetObjectClass(app->activity->clazz); jmethodID mid = env->GetMethodID(cls, "aiJobFinished", "(Ljava/lang/String;Ljava/lang/String;)V");
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (mid) { std::string t = Utf8Bmp(title), x = Utf8Bmp(text); jstring jt = env->NewStringUTF(t.c_str()), jx = env->NewStringUTF(x.c_str());
        env->CallVoidMethod(app->activity->clazz, mid, jt, jx); if (env->ExceptionCheck()) env->ExceptionClear(); env->DeleteLocalRef(jt); env->DeleteLocalRef(jx); }
    env->DeleteLocalRef(cls); if (att) app->activity->vm->DetachCurrentThread();
#else
    (void)title; (void)text;
#endif
}
std::string NativeNetDiagnose() {
#ifdef __ANDROID__
    return std::string("Telefono online: ") + (NativeOnline() ? "sì" : "NO") + "\n" + JavaStaticString("netDiag");
#else
    auto t0 = std::chrono::steady_clock::now();
    HttpResp h = HttpCallPlat("GET", "/v1beta/models?pageSize=1", "diagnostica", "");
    long ms = (long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    char b[256];
    if (h.status == 0) std::snprintf(b, sizeof(b), "HTTPS: ERRORE (%s)\n", h.err.c_str());
    else std::snprintf(b, sizeof(b), "HTTPS: ok (risposta %d in %ld ms)\n", h.status, ms);
    return b;
#endif
}

bool NativeBtAvailable() {
#ifdef __ANDROID__
    return true;
#else
    return false;
#endif
}
static void BtCallVoid(const char* name) {
#ifdef __ANDROID__
    JNIEnv* env; bool att; struct android_app* app; if (!JvmEnv(env, att, app)) return;
    jclass cls = env->GetObjectClass(app->activity->clazz); jmethodID mid = env->GetMethodID(cls, name, "()V");
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (mid) { env->CallVoidMethod(app->activity->clazz, mid); if (env->ExceptionCheck()) env->ExceptionClear(); }
    env->DeleteLocalRef(cls); if (att) app->activity->vm->DetachCurrentThread();
#else
    (void)name;
#endif
}
static std::string BtCallStr(const char* name) {
    std::string out;
#ifdef __ANDROID__
    JNIEnv* env; bool att; struct android_app* app; if (!JvmEnv(env, att, app)) return out;
    jclass cls = env->GetObjectClass(app->activity->clazz); jmethodID mid = env->GetMethodID(cls, name, "()Ljava/lang/String;");
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (mid) { jstring js = (jstring)env->CallObjectMethod(app->activity->clazz, mid); if (env->ExceptionCheck()) env->ExceptionClear();
        if (js) { const char* u = env->GetStringUTFChars(js, nullptr); if (u) { out = u; env->ReleaseStringUTFChars(js, u); } env->DeleteLocalRef(js); } }
    env->DeleteLocalRef(cls); if (att) app->activity->vm->DetachCurrentThread();
#else
    (void)name;
#endif
    return out;
}
void NativeBtInit() { BtCallVoid("btInit"); }
void NativeBtDiscoverable() { BtCallVoid("btDiscoverable"); }
std::string NativeBtPaired() { return BtCallStr("btGetPaired"); }
void NativeBtHost() { BtCallVoid("btHost"); }
void NativeBtDisconnect() { BtCallVoid("btDisconnect"); }
std::string NativeBtStatus() {
#ifdef __ANDROID__
    std::string s = BtCallStr("btStatus"); return s.empty() ? "IDLE" : s;
#else
    return "UNAVAILABLE";
#endif
}
void NativeBtConnect(const std::string& mac) {
#ifdef __ANDROID__
    JNIEnv* env; bool att; struct android_app* app; if (!JvmEnv(env, att, app)) return;
    jclass cls = env->GetObjectClass(app->activity->clazz); jmethodID mid = env->GetMethodID(cls, "btConnect", "(Ljava/lang/String;)V");
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (mid) { jstring js = env->NewStringUTF(mac.c_str()); env->CallVoidMethod(app->activity->clazz, mid, js); if (env->ExceptionCheck()) env->ExceptionClear(); env->DeleteLocalRef(js); }
    env->DeleteLocalRef(cls); if (att) app->activity->vm->DetachCurrentThread();
#else
    (void)mac;
#endif
}
void NativeBtSend(const std::string& msg) {
#ifdef __ANDROID__
    JNIEnv* env; bool att; struct android_app* app; if (!JvmEnv(env, att, app)) return;
    jclass cls = env->GetObjectClass(app->activity->clazz);
    static jmethodID mid = nullptr;
    if (!mid) { mid = env->GetMethodID(cls, "btSend", "(Ljava/lang/String;)V"); if (env->ExceptionCheck()) env->ExceptionClear(); }
    if (mid) { jstring js = env->NewStringUTF(msg.c_str()); env->CallVoidMethod(app->activity->clazz, mid, js); if (env->ExceptionCheck()) env->ExceptionClear(); env->DeleteLocalRef(js); }
    env->DeleteLocalRef(cls); if (att) app->activity->vm->DetachCurrentThread();
#else
    (void)msg;
#endif
}
bool NativeBtPoll(std::string& outLine) {
#ifdef __ANDROID__
    JNIEnv* env; bool att; struct android_app* app; if (!JvmEnv(env, att, app)) return false;
    bool got = false; jclass cls = env->GetObjectClass(app->activity->clazz);
    static jmethodID mid = nullptr;
    if (!mid) { mid = env->GetMethodID(cls, "btPoll", "()Ljava/lang/String;"); if (env->ExceptionCheck()) env->ExceptionClear(); }
    if (mid) { jstring js = (jstring)env->CallObjectMethod(app->activity->clazz, mid); if (env->ExceptionCheck()) env->ExceptionClear();
        if (js) { const char* u = env->GetStringUTFChars(js, nullptr); if (u) { outLine = u; got = true; env->ReleaseStringUTFChars(js, u); } env->DeleteLocalRef(js); } }
    env->DeleteLocalRef(cls); if (att) app->activity->vm->DetachCurrentThread();
    return got;
#else
    (void)outLine; return false;
#endif
}