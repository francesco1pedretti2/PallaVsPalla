#include "audio_synth.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifndef PI
#define PI 3.14159265358979323846f
#endif
typedef enum WaveForm { WF_SINE=0, WF_SQUARE, WF_SAW, WF_NOISE } WaveForm;
static Sound SynthTone(float fStart, float fEnd, float duration, WaveForm wf, float volume) {
    const unsigned int sr = 22050; unsigned int frames = (unsigned int)(sr * duration); if (frames < 64) frames = 64;
    short* pcm = (short*)RL_MALLOC(frames * sizeof(short));
    if (!pcm) { Sound e = {0}; return e; }
    float phase = 0.0f;
    for (unsigned int i = 0; i < frames; i++) {
        float t = (float)i / (float)frames, freq = fStart + (fEnd - fStart) * t; if (freq < 30.0f) freq = 30.0f;
        phase += 2.0f * PI * freq / (float)sr;
        float env = powf(1.0f - t, 1.55f), s = 0.0f;
        if (wf == WF_SINE) s = sinf(phase);
        else if (wf == WF_SQUARE) s = (sinf(phase) >= 0.0f) ? 1.0f : -1.0f;
        else if (wf == WF_SAW) s = 2.0f * ((phase / (2.0f * PI)) - floorf(phase / (2.0f * PI))) - 1.0f;
        else s = ((float)(rand() % 20001) / 10000.0f) - 1.0f;
        float out = s * env * volume * 32767.0f;
        if (out > 32767.0f) out = 32767.0f; if (out < -32767.0f) out = -32767.0f;
        pcm[i] = (short)out;
    }
    Wave w = {0}; w.frameCount = frames; w.sampleRate = sr; w.sampleSize = 16; w.channels = 1; w.data = pcm;
    Sound snd = LoadSoundFromWave(w); UnloadWave(w); return snd;
}

static void Wr32(unsigned char* p, unsigned int v) { p[0]=(unsigned char)(v&255); p[1]=(unsigned char)((v>>8)&255); p[2]=(unsigned char)((v>>16)&255); p[3]=(unsigned char)((v>>24)&255); }
static void Wr16(unsigned char* p, unsigned short v) { p[0]=(unsigned char)(v&255); p[1]=(unsigned char)((v>>8)&255); }

static void BuildBgm(GameAudio* a) {
    const unsigned int sr = 22050;
    const float stepDur = 0.20f; // 150 BPM ottavi (64 step = 12.8s loop perfetto)
    const unsigned int steps = 64;
    const unsigned int frames = (unsigned int)(sr * stepDur * steps);
    const unsigned int dataSize = frames * 2;
    unsigned char* wav = (unsigned char*)RL_MALLOC(44 + dataSize);
    if (!wav) return;
    memcpy(wav, "RIFF", 4); Wr32(wav+4, 36 + dataSize); memcpy(wav+8, "WAVEfmt ", 8);
    Wr32(wav+16, 16); Wr16(wav+20, 1); Wr16(wav+22, 1); Wr32(wav+24, sr); Wr32(wav+28, sr*2); Wr16(wav+32, 2); Wr16(wav+34, 16);
    memcpy(wav+36, "data", 4); Wr32(wav+40, dataSize);

    // Progressione Am - F - C - G
    const float bassF[4] = { 110.0f, 87.31f, 130.81f, 98.00f };
    const float arpF[4][4] = {
        { 440.0f, 523.25f, 659.25f, 523.25f },
        { 349.23f, 440.0f, 523.25f, 440.0f },
        { 523.25f, 659.25f, 783.99f, 659.25f },
        { 392.00f, 493.88f, 587.33f, 493.88f }
    };
    short* pcm = (short*)(wav + 44);
    float phBass = 0.0f, phLead = 0.0f, phPad = 0.0f;
    for (unsigned int i = 0; i < frames; i++) {
        float tTot = (float)i / (float)sr;
        int st = (int)(tTot / stepDur); if (st >= (int)steps) st = steps - 1;
        float stT = (tTot - st * stepDur) / stepDur;
        int bar = (st / 16) % 4;
        float fb = bassF[bar];
        float fl = arpF[bar][st % 4];
        phBass += 2.0f * PI * fb / (float)sr;
        phLead += 2.0f * PI * fl / (float)sr;
        phPad  += 2.0f * PI * (fb * 2.0f) / (float)sr;

        float bassEnv = ((st & 1) == 0) ? powf(1.0f - stT, 0.8f) : 0.45f * powf(1.0f - stT, 1.2f);
        float bass = (sinf(phBass) + 0.35f * sinf(phBass * 2.0f)) * bassEnv * 0.28f;
        float leadEnv = powf(1.0f - stT, 1.6f);
        float tri = 2.0f * fabsf(2.0f * (phLead / (2.0f * PI) - floorf(phLead / (2.0f * PI) + 0.5f))) - 1.0f;
        float lead = tri * leadEnv * 0.18f;
        float pad = sinf(phPad) * 0.08f;
        float kick = ((st % 4) == 0 && stT < 0.35f) ? sinf(2.0f * PI * (95.0f - 55.0f * stT) * (stT * stepDur)) * powf(1.0f - stT / 0.35f, 1.8f) * 0.25f : 0.0f;

        float s = (bass + lead + pad + kick) * 32767.0f * 0.55f;
        if (s > 32767.0f) s = 32767.0f; if (s < -32767.0f) s = -32767.0f;
        pcm[i] = (short)s;
    }
    a->bgmWav = wav;
    a->bgm = LoadMusicStreamFromMemory(".wav", wav, (int)(44 + dataSize));
    if (a->bgm.ctxData != NULL) {
        a->bgm.looping = true;
        PlayMusicStream(a->bgm);
        a->bgmReady = true;
    }
}

GameAudio Audio_Init(void) {
    GameAudio a = {0};
    a.sounds[SFX_BOUNCE] = SynthTone(240,130,0.05f,WF_SINE,0.18f); a.sounds[SFX_HIT] = SynthTone(190,70,0.09f,WF_SQUARE,0.22f);
    a.sounds[SFX_CRIT] = SynthTone(330,85,0.16f,WF_SAW,0.26f); a.sounds[SFX_BLADE] = SynthTone(640,410,0.06f,WF_SAW,0.16f);
    a.sounds[SFX_SHOOT] = SynthTone(540,210,0.06f,WF_SQUARE,0.14f); a.sounds[SFX_LASER] = SynthTone(920,260,0.16f,WF_SAW,0.20f);
    a.sounds[SFX_BOOM] = SynthTone(130,35,0.28f,WF_NOISE,0.30f); a.sounds[SFX_KO] = SynthTone(260,45,0.35f,WF_SAW,0.26f);
    a.sounds[SFX_CLICK] = SynthTone(520,680,0.04f,WF_SINE,0.15f); a.sounds[SFX_WIN] = SynthTone(440,880,0.32f,WF_SINE,0.26f);
    a.sounds[SFX_TIME] = SynthTone(160,45,0.45f,WF_SINE,0.32f);
    BuildBgm(&a);
    a.initialized = true; return a;
}
void Audio_Play(const GameAudio* a, SfxId id, bool on) { if (on && a && a->initialized && id >= 0 && id < SFX_COUNT) PlaySound(a->sounds[id]); }
void Audio_UpdateMusic(GameAudio* a, bool enabled, float volume) {
    if (!a || !a->bgmReady) return;
    if (enabled && volume > 0.01f) {
        if (!IsMusicStreamPlaying(a->bgm)) ResumeMusicStream(a->bgm);
        SetMusicVolume(a->bgm, volume * 0.42f);
        UpdateMusicStream(a->bgm);
    } else if (IsMusicStreamPlaying(a->bgm)) {
        PauseMusicStream(a->bgm);
    }
}
void Audio_Unload(GameAudio* a) {
    if (!a || !a->initialized) return;
    if (a->bgmReady) { StopMusicStream(a->bgm); UnloadMusicStream(a->bgm); a->bgmReady = false; }
    if (a->bgmWav) { RL_FREE(a->bgmWav); a->bgmWav = NULL; }
    for (int i = 0; i < SFX_COUNT; i++) UnloadSound(a->sounds[i]);
    a->initialized = false;
}