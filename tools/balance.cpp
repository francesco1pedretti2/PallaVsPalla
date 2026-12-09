// Strumento di bilanciamento: fa combattere tutte le palle tra loro e ricalcola vita/danno/potenza verso un obiettivo per rarita.
// Compilare (senza raylib):  g++ -std=c++17 -O2 -Isrc -Itools/stub -o balance tools/balance.cpp tools/stub_raylib.cpp src/game.cpp src/ball_vm.cpp
// Poi:  ./balance 130  -> scrive /tmp/balance_out.txt, da copiare nella tabella kTuned di src/game.cpp.
#include "../repo/src/game.hpp"
#include <chrono>
#include <cstdio>
#include <cmath>
#include <algorithm>
static float RR(std::vector<float>& wr, int n, std::vector<BallDef*>& balls, unsigned seed){
  srand(seed); std::vector<int> wins(n,0), tot(n,0);
  for(int i=0;i<n;i++) for(int j=i+1;j<n;j++){ // ogni coppia una volta: lato e mira alternati
      bool swap=((i+j+seed)&1); BallDef* A=balls[swap?j:i]; BallDef* B=balls[swap?i:j]; ArenaMatch m; m.Init({{A,nullptr}},{{B,nullptr}},false,false,((i*7+j)&1)?0.35f:-0.35f,0,0,1.0f,0.0f);
      float t=0; while(!m.ended&&t<100){ m.Update(1/60.0f,nullptr,false); t+=1/60.0f; }
      int w=(m.winnerTeam==0)?(swap?j:i):(swap?i:j); int l=(w==i)?j:i; wins[w]++; tot[w]++; tot[l]++; }
  float err=0; wr.assign(n,0); for(int i=0;i<n;i++){ wr[i]=tot[i]?(float)wins[i]/tot[i]:0.5f; } return err;
}
int main(int argc,char** argv){
  setvbuf(stdout,NULL,_IONBF,0); auto& db=GetBallCatalog(); int n=(int)db.size(); std::vector<BallDef*> balls; for(auto& b:db) balls.push_back(&b);
  const float target[6]={0.40f,0.45f,0.50f,0.55f,0.60f,0.65f}; int iters=argc>1?atoi(argv[1]):12; std::vector<float> wr, avg;
  for(int it=0;it<=iters;it++){
    auto t0=std::chrono::steady_clock::now(); RR(wr,n,balls,100+it*13); double dt=std::chrono::duration<double>(std::chrono::steady_clock::now()-t0).count();
    float maxe=0, sum=0; for(int i=0;i<n;i++){ float e=target[(int)db[i].rarity]-wr[i]; maxe=std::max(maxe,std::fabs(e)); sum+=std::fabs(e); }
    std::printf("iter %2d  (%.0fs)  errore medio %.3f  massimo %.3f\n",it,dt,sum/n,maxe);
    if(it==iters) break;
    float damp=1.0f/(1.0f+it*0.08f);
    for(int i=0;i<n;i++){ if(avg.size()<(size_t)n) avg.assign(n,0.5f); avg[i]=(it==0)?wr[i]:0.5f*avg[i]+0.5f*wr[i]; float e=target[(int)db[i].rarity]-avg[i]; float sc=std::exp(1.3f*e*damp); BallDef& b=db[i];
      float hp=b.hp*std::pow(sc,0.30f), dm=b.dmg*std::pow(sc,0.45f), pw=b.power*std::pow(sc,0.80f);
      b.hp=(int)std::lround(std::max(100.0f,std::min(500.0f,hp))); b.dmg=(int)std::lround(std::max(2.0f,std::min(40.0f,dm))); b.power=std::max(0.2f,std::min(4.0f,pw)); }
  }
  FILE* f=fopen("/tmp/balance_out.txt","w"); for(int i=0;i<n;i++) fprintf(f,"%s %d %d %.2f %.3f %d\n",db[i].id.c_str(),db[i].hp,db[i].dmg,db[i].power,avg.empty()?wr[i]:avg[i],(int)db[i].rarity); fclose(f);
  std::printf("FATTO\n");
}
