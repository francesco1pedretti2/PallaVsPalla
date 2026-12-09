#include "raylib.h"
#include <cstdlib>
#include <cmath>
int GetRandomValue(int a,int b){ return a + rand()%(b-a+1); }
bool CheckCollisionPointRec(Vector2 p,Rectangle r){ return p.x>=r.x&&p.x<=r.x+r.width&&p.y>=r.y&&p.y<=r.y+r.height; }
bool CheckCollisionCircleRec(Vector2 c,float rad,Rectangle r){ float cx=fmaxf(r.x,fminf(c.x,r.x+r.width)), cy=fmaxf(r.y,fminf(c.y,r.y+r.height)); float dx=c.x-cx, dy=c.y-cy; return dx*dx+dy*dy<=rad*rad; }
double GetTime(void){ return 0; }
void PlaySound(Sound){} 
// audio_synth.h usati da game.cpp
#include "../repo/src/audio_synth.h"
void Audio_Play(const GameAudio*, SfxId, bool) {}
