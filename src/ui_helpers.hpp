#ifndef UI_HELPERS_HPP
#define UI_HELPERS_HPP
#include "game.hpp"
#include "render.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <sstream>
#include <string>

#define SND(id) Audio_Play(&audio, id, soundOn)

void StartDiag();

inline std::string ClipGet() {
#ifdef __ANDROID__
    return NativeClipboardGet();
#else
    const char* c = GetClipboardText(); return c ? std::string(c) : std::string();
#endif
}
inline void ClipSet(const std::string& s) {
#ifdef __ANDROID__
    NativeClipboardSet(s);
#else
    SetClipboardText(s.c_str());
#endif
}

inline float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
inline Color A(Color c, float a) { return Fade2(c, a); }
inline int ClampI(int v, int a, int b) { return v < a ? a : (v > b ? b : v); }
inline float ClampF(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }

inline Rarity SuggestRarity(float wr) {
    static const float cut[5] = { 0.425f, 0.475f, 0.525f, 0.575f, 0.625f };
    int r = 0; while (r < 5 && wr >= cut[r]) r++; return (Rarity)r;
}
inline char TierLetter(float wr) { return wr >= 0.65f ? 'S' : (wr >= 0.57f ? 'A' : (wr >= 0.50f ? 'B' : (wr >= 0.43f ? 'C' : 'D'))); }
inline Color TierColor(char t) {
    switch (t) {
        case 'S': return Pal::Gold;
        case 'A': return Pal::Green;
        case 'B': return Pal::Cyan;
        case 'C': return Pal::Orange;
        default: return Pal::Red;
    }
}

inline const char* kMutName[8] = { "Nessuno", "Lento", "Giganti", "Ostacoli", "Danno x2", "Vita 1/2", "Veloce", "Caos" };
inline const char* kMutTip[8] = { "Partita normale", "Il tempo scorre al 60%", "Tutte le palle giganti", "Pilastri nell'arena", "Danno raddoppiato", "Metà vita", "Velocità 1.5x", "Mutatore casuale a round" };

inline const char* kModeName[9] = { "1 vs 1 Classico", "2 vs 2 Squadre", "Fusion Mode", "1v1 Classificata", "Torneo Upgrade", "Sasso Carta Forbice", "Sopravvivenza", "Boss: Titano", "Brawl Arena" };
inline const char* kModeDesc[9] = { "Duello 3D classico. Vince chi vince 2 round su 3.", "Tu + alleato contro 2 nemici.", "Fondi 2 palle e usa entrambe le abilità.",
                                    "Classificata: +30 RP vittoria, -15 sconfitta.", "Potenziamenti permanenti dopo ogni round.", "Mini-duello RPS per +25 HP e +2 DMG.",
                                    "Ondate infinite sempre più forti.", "Affronta il Boss Titano da 900 HP!", "Muovi TU la palla come un brawler e spara!" };
inline const char* kModeTag[9] = { "1v1", "2v2", "FUSE", "RANK", "UPG", "RPS", "WAVE", "BOSS", "BRAWL" };
inline Color ModeAccent(int i) {
    const Color a[9] = { Pal::Cyan, Pal::Blue, Pal::Purple, Pal::Gold, Pal::Orange, Pal::Pink, Pal::Green, Pal::Red, { 56, 232, 180, 255 } };
    return a[i % 9];
}

inline bool HasKeyLine(const std::string& text, const char* key) {
    std::istringstream is(text); std::string l; size_t kl = std::strlen(key);
    while (std::getline(is, l)) {
        size_t i = 0; while (i < l.size() && (l[i] == ' ' || l[i] == '*' || l[i] == '-' || l[i] == '#' || l[i] == '`')) i++;
        if (l.size() - i > kl && (l[i + kl] == ':' || l[i + kl] == '=' || l[i + kl] == ' ' || l[i + kl] == '*')) {
            bool ok = true; for (size_t k = 0; k < kl; k++) if (std::toupper((unsigned char)l[i + k]) != key[k]) { ok = false; break; }
            if (ok) return true;
        }
    }
    return false;
}

inline std::string NewCustomId() {
    static int counter = 0; counter++;
    return "custom_" + std::to_string((long long)std::time(nullptr)) + "_" + std::to_string(counter) + "_" + std::to_string((int)GetBallCatalog().size());
}

inline std::string ScriptText(const BallDef& d) {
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

inline void ApplyDraftTo(BallDef& dst, const BallDef& src) {
    if (!src.name.empty()) dst.name = src.name;
    dst.rarity = src.rarity; dst.color = src.color; dst.accentColor = src.accentColor;
    dst.pattern = src.pattern; dst.trailStyle = src.trailStyle; dst.contactMode = src.contactMode;
    dst.hp = ClampI(src.hp, 50, 2000); dst.dmg = ClampI(src.dmg, 0, 500);
    dst.speedMult = ClampF(src.speedMult, 0.2f, 5.0f); dst.baseRadius = ClampF(src.baseRadius, 0.3f, 3.5f);
    dst.power = ClampF(src.power, 0.2f, 5.0f); dst.regen = ClampF(src.regen, 0.0f, 200.0f); dst.shield = ClampI(src.shield, 0, 5000); dst.reflect = ClampI(src.reflect, 0, 500); dst.lifesteal = ClampF(src.lifesteal, 0.0f, 200.0f);
    dst.visualStyle = src.visualStyle.empty() ? "none" : src.visualStyle; dst.desc = src.desc; dst.scriptRules = src.scriptRules; dst.pyCode = src.pyCode;
    if (dst.isCustom) dst.customPrompt = ScriptText(dst);
}
#endif