#ifndef UI_HPP
#define UI_HPP
#include "raylib.h"
#include <string>

struct InputState {
    Vector2 pos{0, 0};
    Vector2 pressPos{0, 0};
    bool pressed = false;
    bool down = false;
    bool released = false;
    float wheel = 0.0f;
    float dragDx = 0.0f, dragDy = 0.0f;
    float dragDist = 0.0f;
    std::string typed;
    int backspaces = 0;
    bool enter = false, ctrlV = false, back = false;
    bool nativeTextReady = false; std::string nativeText;
};

// Palette dinamiche identiche a Music Engine (CYAN, MATRIX, AMBER, BLUEY, GOLD, BLOOD)
namespace Pal {
    inline Color Bg0{5, 5, 8, 255}, Bg1{10, 14, 22, 255};
    inline Color Panel{8, 16, 26, 222}, PanelHi{14, 26, 40, 240}, Border{0, 255, 204, 155};
    inline Color Text{235, 255, 250, 255}, Muted{140, 205, 195, 255}, Dim{84, 128, 124, 255};
    inline Color Cyan{0, 255, 204, 255}, Green{5, 255, 161, 255}, Red{255, 40, 88, 255};
    inline Color Gold{255, 170, 0, 255}, Purple{184, 96, 255, 255}, Blue{0, 229, 255, 255}, Orange{255, 120, 40, 255}, Pink{255, 0, 127, 255};
    void SetTheme(int idx);
    int ThemeIdx();
    const char* ThemeName(int idx);
}

Color Mix(Color a, Color b, float t);
Color Lighten(Color c, float f);
Color Fade2(Color c, float a);

class UI {
public:
    Font font{}, bold{};
    bool fontsLoaded = false;
    float W = 1067.0f, H = 600.0f, scale = 1.0f;
    InputState in;
    bool enabled = true;
    Texture2D glow{};

    void Init();
    void Unload();
    void Begin(const InputState& input, float virtW, float uiScale);

    Vector2 Measure(const char* s, float sz, bool b = false) const;
    void Text(const char* s, float x, float y, float sz, Color c, bool b = false) const;
    void TextC(const char* s, float cx, float cy, float sz, Color c, bool b = true) const;
    void TextR(const char* s, float rx, float y, float sz, Color c, bool b = false) const;
    void TextOut(const char* s, float cx, float cy, float sz, Color c, float th = 1.6f) const;
    void GlitchText(const char* s, float x, float y, float sz, Color mainCol, float t) const;
    void GlitchTextC(const char* s, float cx, float cy, float sz, Color mainCol, float t) const;
    float Wrap(const std::string& text, float x, float y, float maxW, float sz, Color c, bool draw = true, bool b = false, int maxLines = 0) const;
    std::string Fit(const std::string& s, float maxW, float sz, bool b = false) const;

    void Shadow(Rectangle r, float radius, float spread, unsigned char alpha) const;
    void Panel(Rectangle r, float radius, Color fill, Color border, float bw = 1.5f, bool shadow = true) const;
    void Pill(Rectangle r, const char* label, Color bg, Color fg, float sz) const;
    void Bar(Rectangle r, float t, Color fill, Color back) const;
    void Heart(float cx, float cy, float s, Color c) const;
    void Orb(float cx, float cy, float r, Color c) const;

    bool Inside(Rectangle r, Vector2 p) const;
    bool Held(Rectangle r) const;
    bool Click(Rectangle r) const;
    bool Button(Rectangle r, const char* label, Color base, Color text, float sz, bool disabled = false) const;
    bool Slider(Rectangle r, float& v, float mn, float mx, Color accent, bool integer = false) const;
    bool Chip(Rectangle r, const char* label, Color accent, bool active, float sz) const;

    void ScissorBegin(Rectangle r) const;
    void ScissorEnd() const;
};

#endif