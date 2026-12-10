#include "ball_vm.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <sstream>

#ifndef PI
#define PI 3.14159265358979323846f
#endif

const char* RarityName(Rarity r) {
    static const char* n[6] = { "RARO", "SUPER RARO", "EPICO", "MITICO", "LEGGENDARIO", "ULTRA" };
    return n[(int)r % 6];
}
Color RarityColor(Rarity r) {
    static const Color c[6] = { {59,130,246,255}, {16,185,129,255}, {168,85,247,255}, {255,55,115,255}, {245,180,25,255}, {34,211,238,255} };
    return c[(int)r % 6];
}
Rarity ParseRarityName(const std::string& s) {
    std::string u=s; for(char& c:u) c=(char)std::toupper((unsigned char)c);
    if (u.find("SUPER")!=std::string::npos) return Rarity::SuperRaro;
    if (u.find("EPIC")!=std::string::npos) return Rarity::Epico;
    if (u.find("MITIC")!=std::string::npos||u.find("MYTH")!=std::string::npos) return Rarity::Mitico;
    if (u.find("LEGG")!=std::string::npos||u.find("LEGEND")!=std::string::npos) return Rarity::Leggendario;
    if (u.find("ULTRA")!=std::string::npos) return Rarity::Ultra;
    return Rarity::Raro;
}
const char* VmTrigName(VmTrig t) {
    static const char* n[10]={"ON_START","EVERY","ON_FRAME","ON_WALL","ON_HIT","ON_HURT","ON_KILL","WHEN","ON_PROJ_HIT","ON_SHIELD_BREAK"};
    return n[(int)t%10];
}
const char* VmActName(VmAct a) {
    static const char* n[42]={
        "SET_VAR","ADD_STAT","DAMAGE","HEAL","STEAL_HP","STEAL_ABILITY",
        "PROJ","LASER","ULTRA_BEAM","BLACK_HOLE","WALL_BARRIER","GRAVITY_FLIP",
        "TIME_SCALE","TELEPORT","DASH","INVERT_VEL","STUN","SLOW","POISON",
        "FREEZE_PROJ","EXPLODE","SHOCKWAVE","SPAWN_MINION","SPAWN_TURRET",
        "HAZARD","PULL","PUSH","SET_POS","SET_VEL","DRAW_FX",
        "METEOR","CHAIN_LIGHTNING","SHIELD_BURST","VAMPIRIC_AURA","ORBIT_SAW","MAGNET_FIELD",
        "CONFUSE","SWAP_POS","GIANT_MODE","MIRROR_CLONE","HOMING_MISSILE","CLEANSE_HEAL"
    };
    return n[(int)a%42];
}
VmTrig ParseTrigName(const std::string& s) {
    std::string u=s; for(char& c:u) c=(char)std::toupper((unsigned char)c);
    for(int i=0;i<10;i++) if(u==VmTrigName((VmTrig)i)) return (VmTrig)i;
    return (VmTrig)std::max(0, std::min(9, std::atoi(u.c_str())));
}
VmAct ParseActName(const std::string& s) {
    std::string u=s; for(char& c:u) c=(char)std::toupper((unsigned char)c);
    for(int i=0;i<42;i++) if(u==VmActName((VmAct)i)) return (VmAct)i;
    return (VmAct)std::max(0, std::min(41, std::atoi(u.c_str())));
}

struct Parser {
    const char* p; const EvalContext& ctx; int depth = 0;
    void skip() { while (*p==' '||*p=='\t'||*p=='\r'||*p=='\n') p++; }
    float parseOr() { float v=parseAnd(); while(true){skip();if(p[0]=='|'&&p[1]=='|'){p+=2;float r=parseAnd();v=(v!=0||r!=0)?1.0f:0.0f;}else break;} return v; }
    float parseAnd() { float v=parseEq(); while(true){skip();if(p[0]=='&'&&p[1]=='&'){p+=2;float r=parseEq();v=(v!=0&&r!=0)?1.0f:0.0f;}else break;} return v; }
    float parseEq() { float v=parseRel(); while(true){skip();if(p[0]=='='&&p[1]=='='){p+=2;v=(fabsf(v-parseRel())<0.001f)?1.0f:0.0f;}else if(p[0]=='!'&&p[1]=='='){p+=2;v=(fabsf(v-parseRel())>=0.001f)?1.0f:0.0f;}else break;} return v; }
    float parseRel() { float v=parseAdd(); while(true){skip();if(p[0]=='<'&&p[1]=='='){p+=2;v=(v<=parseAdd())?1.0f:0.0f;}else if(p[0]=='>'&&p[1]=='='){p+=2;v=(v>=parseAdd())?1.0f:0.0f;}else if(*p=='<'){p++;v=(v<parseAdd())?1.0f:0.0f;}else if(*p=='>'){p++;v=(v>parseAdd())?1.0f:0.0f;}else break;} return v; }
    float parseAdd() { float v=parseMul(); while(true){skip();if(*p=='+'){p++;v+=parseMul();}else if(*p=='-'){p++;v-=parseMul();}else break;} return v; }
    float parseMul() { float v=parsePow(); while(true){skip();if(*p=='*'){p++;v*=parsePow();}else if(*p=='/'){p++;float r=parsePow();v=(fabsf(r)>0.0001f)?v/r:0;}else if(*p=='%'){p++;float r=parsePow();v=(fabsf(r)>0.0001f)?fmodf(v,r):0;}else break;} return v; }
    float parsePow() { float v=parseUnary(); skip(); if(*p=='^'){p++;v=powf(v,parseUnary());} return v; }
    float parseUnary() { skip(); if(*p=='-'){p++;return -parseUnary();} if(*p=='+'){p++;return parseUnary();} if(*p=='!'){p++;return(parseUnary()==0)?1.0f:0.0f;} return parsePrimary(); }
    float lookup(const std::string& id) {
        if(id=="hp")return ctx.hp; if(id=="maxhp")return ctx.maxHp; if(id=="hppct")return ctx.hppct;
        if(id=="dmg")return ctx.dmg; if(id=="speed")return ctx.speed; if(id=="r")return ctx.r;
        if(id=="x")return ctx.x; if(id=="y")return ctx.y; if(id=="vx")return ctx.vx; if(id=="vy")return ctx.vy;
        if(id=="blades")return ctx.blades; if(id=="shield")return ctx.shield;
        if(id=="ehp")return ctx.ehp; if(id=="emaxhp")return ctx.emaxHp; if(id=="ehppct")return ctx.ehppct;
        if(id=="ex")return ctx.ex; if(id=="ey")return ctx.ey; if(id=="evx")return ctx.evx; if(id=="evy")return ctx.evy; if(id=="er")return ctx.er;
        if(id=="dist")return ctx.dist; if(id=="angle")return ctx.angle; if(id=="time")return ctx.time;
        if(id=="bounces")return ctx.bounces; if(id=="hits")return ctx.hits; if(id=="hurts")return ctx.hurts;
        if(id=="ax")return ctx.ax; if(id=="ay")return ctx.ay; if(id=="aw")return ctx.aw; if(id=="ah")return ctx.ah;
        if(id=="allies")return ctx.allies; if(id=="enemies")return ctx.enemies; if(id=="i")return ctx.loopI;
        if(id=="pi")return PI; if(id=="rand")return (float)rand()/(float)RAND_MAX;
        if(id.size()==2&&id[0]=='v'&&id[1]>='0'&&id[1]<='5'&&ctx.vars) return ctx.vars[id[1]-'0'];
        return 0.0f;
    }
    float parsePrimary() {
        skip(); if (depth>32) return 0.0f;
        if (*p=='(') { p++; depth++; float v=parseOr(); depth--; skip(); if(*p==')')p++; return v; }
        if (std::isdigit((unsigned char)*p)||*p=='.') { char* e=nullptr; float v=std::strtof(p,&e); if(e>p)p=e; return v; }
        if (std::isalpha((unsigned char)*p)||*p=='_') {
            std::string id; while(std::isalnum((unsigned char)*p)||*p=='_'){id.push_back((char)std::tolower((unsigned char)*p));p++;} skip();
            if (*p=='(') {
                p++; depth++; std::vector<float> a; skip();
                if (*p!=')') { a.push_back(parseOr()); while(true){skip();if(*p==','){p++;a.push_back(parseOr());}else break;} }
                skip(); if(*p==')')p++; depth--;
                float a0=a.size()>0?a[0]:0, a1=a.size()>1?a[1]:0, a2=a.size()>2?a[2]:0;
                if(id=="sin")return sinf(a0); if(id=="cos")return cosf(a0); if(id=="abs")return fabsf(a0);
                if(id=="sqrt")return sqrtf(std::max(0.0f,a0)); if(id=="floor")return floorf(a0); if(id=="ceil")return ceilf(a0);
                if(id=="atan2")return atan2f(a0,a1); if(id=="atan")return atanf(a0); if(id=="tan")return tanf(a0); if(id=="pow")return powf(a0,a1); if(id=="round")return roundf(a0);
                if(id=="sign")return a0>0?1.0f:(a0<0?-1.0f:0.0f); if(id=="lerp")return a0+(a1-a0)*a2; if(id=="log")return a0>0?logf(a0):0.0f;
                if(id=="rand"||id=="random"){ float u=(float)rand()/(float)RAND_MAX; return a.size()>=2?a0+(a1-a0)*u:(a.size()==1?a0*u:u); }
                if(id=="min")return std::min(a0,a1); if(id=="max")return std::max(a0,a1); if(id=="clamp")return std::max(a1,std::min(a2,a0));
                return 0.0f;
            }
            return lookup(id);
        }
        return 0.0f;
    }
};
float EvalExpr(const std::string& expr, const EvalContext& ctx) { if(expr.empty())return 0.0f; float r=Parser{expr.c_str(),ctx,0}.parseOr(); return std::isfinite(r)?r:0.0f; }

static std::string Trim(std::string s) {
    while (!s.empty() && (s.front()==' '||s.front()=='\t'||s.front()=='\r'||s.front()=='\n')) s.erase(0,1);
    while (!s.empty() && (s.back()==' '||s.back()=='\t'||s.back()=='\r'||s.back()=='\n')) s.pop_back();
    return s;
}
static bool IdCh(char c) { return std::isalnum((unsigned char)c) || c=='_'; }

static std::vector<std::pair<std::string, std::string>> SplitKV(const std::string& line) {
    std::vector<std::pair<std::string, std::string>> out; size_t i=0, n=line.size();
    while (i<n) {
        while (i<n && (line[i]==' '||line[i]=='\t'||line[i]==',')) i++;
        if (i>=n) break;
        size_t ks=i; while (i<n && IdCh(line[i])) i++;
        if (i==ks || i>=n || line[i]!='=') { while (i<n && line[i]!=' ' && line[i]!='\t' && line[i]!=',') i++; continue; }
        std::string key=line.substr(ks,i-ks); for(char& c:key) c=(char)std::tolower((unsigned char)c);
        i++; while(i<n&&(line[i]==' '||line[i]=='\t')) i++;
        std::string val;
        if (i<n && (line[i]=='"'||line[i]=='\''||(unsigned char)line[i]==0xE2)) {
            char q=line[i];
            if ((unsigned char)q==0xE2) {
                if (i+2<n && (unsigned char)line[i+1]==0x80 && ((unsigned char)line[i+2]==0x9C||(unsigned char)line[i+2]==0x9D)) {
                    i+=3; while (i<n && !(i+2<n && (unsigned char)line[i]==0xE2 && (unsigned char)line[i+1]==0x80 && ((unsigned char)line[i+2]==0x9D||(unsigned char)line[i+2]==0x9C))) val.push_back(line[i++]);
                    if (i<n) i+=3;
                }
            } else {
                i++; while (i<n && line[i]!=q) { if (line[i]=='\\' && i+1<n) i++; val.push_back(line[i++]); }
                if (i<n) i++;
            }
        } else {
            int par=0;
            while (i<n) {
                if (line[i]=='(') par++; else if (line[i]==')' && par>0) par--;
                if (par==0 && line[i]==',') break;
                if (par==0 && (line[i]==' '||line[i]=='\t')) {
                    size_t j=i; while (j<n && (line[j]==' '||line[j]=='\t')) j++;
                    size_t k=j; while (k<n && IdCh(line[k])) k++;
                    if (j>=n || (k>j && k<n && line[k]=='=')) break;
                    val.append(line, i, j-i); i=j; continue;
                }
                val.push_back(line[i++]);
            }
        }
        out.push_back({key, Trim(val)});
    }
    return out;
}

static std::string NormName(const std::string& s) {
    std::string u; for (char c : s) { if (c==' '||c=='-') u.push_back('_'); else if (std::isalnum((unsigned char)c)||c=='_') u.push_back((char)std::toupper((unsigned char)c)); }
    return u;
}
static bool TryAct(const std::string& raw, VmAct& out) {
    std::string u=NormName(raw); if (u.empty()) return false;
    for (int i=0;i<42;i++) if (u==VmActName((VmAct)i)) { out=(VmAct)i; return true; }
    static const struct { const char* a; VmAct v; } al[] = {
        {"PROJECTILE",VmAct::PROJ},{"SHOOT",VmAct::PROJ},{"FIRE",VmAct::PROJ},{"BULLET",VmAct::PROJ},{"PROIETTILI",VmAct::PROJ},{"PROIETTILE",VmAct::PROJ},{"SPARA",VmAct::PROJ},
        {"BLACKHOLE",VmAct::BLACK_HOLE},{"GRAVITY_WELL",VmAct::BLACK_HOLE},{"BUCO_NERO",VmAct::BLACK_HOLE},
        {"BARRIER",VmAct::WALL_BARRIER},{"WALL",VmAct::WALL_BARRIER},{"SPAWN_WALL",VmAct::WALL_BARRIER},{"MURO",VmAct::WALL_BARRIER},{"BARRIERA",VmAct::WALL_BARRIER},
        {"GRAVITY",VmAct::GRAVITY_FLIP},{"FLIP_GRAVITY",VmAct::GRAVITY_FLIP},{"REVERSE_GRAVITY",VmAct::GRAVITY_FLIP},{"GRAVITA",VmAct::GRAVITY_FLIP},
        {"TIME_STOP",VmAct::TIME_SCALE},{"STOP_TIME",VmAct::TIME_SCALE},{"FREEZE_TIME",VmAct::TIME_SCALE},{"TIMESCALE",VmAct::TIME_SCALE},{"SLOW_TIME",VmAct::TIME_SCALE},{"TIME",VmAct::TIME_SCALE},{"FERMA_TEMPO",VmAct::TIME_SCALE},{"TEMPO",VmAct::TIME_SCALE},
        {"WARP",VmAct::TELEPORT},{"BLINK",VmAct::TELEPORT},{"TELETRASPORTO",VmAct::TELEPORT},
        {"CHARGE",VmAct::DASH},{"BOOST",VmAct::DASH},{"LUNGE",VmAct::DASH},{"SCATTO",VmAct::DASH},
        {"REVERSE",VmAct::INVERT_VEL},{"REVERSE_VELOCITY",VmAct::INVERT_VEL},{"INVERT",VmAct::INVERT_VEL},{"INVERT_VELOCITY",VmAct::INVERT_VEL},{"INVERTI",VmAct::INVERT_VEL},
        {"FREEZE",VmAct::STUN},{"PARALYZE",VmAct::STUN},{"STORDISCI",VmAct::STUN},{"SLOWDOWN",VmAct::SLOW},{"RALLENTA",VmAct::SLOW},{"DOT",VmAct::POISON},{"VENOM",VmAct::POISON},{"VELENO",VmAct::POISON},
        {"CLEAR_PROJECTILES",VmAct::FREEZE_PROJ},{"DESTROY_PROJ",VmAct::FREEZE_PROJ},{"ERASE_PROJ",VmAct::FREEZE_PROJ},{"DISTRUGGI_PROIETTILI",VmAct::FREEZE_PROJ},
        {"BOMB",VmAct::EXPLODE},{"BLAST",VmAct::EXPLODE},{"EXPLOSION",VmAct::EXPLODE},{"ESPLOSIONE",VmAct::EXPLODE},{"ESPLODI",VmAct::EXPLODE},{"WAVE",VmAct::SHOCKWAVE},{"ONDA",VmAct::SHOCKWAVE},
        {"MINION",VmAct::SPAWN_MINION},{"SPAWN",VmAct::SPAWN_MINION},{"CLONE",VmAct::SPAWN_MINION},{"SUMMON",VmAct::SPAWN_MINION},{"CLONI",VmAct::SPAWN_MINION},
        {"TURRET",VmAct::SPAWN_TURRET},{"SPAWN_CANNON",VmAct::SPAWN_TURRET},{"TORRETTA",VmAct::SPAWN_TURRET},
        {"TRAP",VmAct::HAZARD},{"ZONE",VmAct::HAZARD},{"TRAPPOLA",VmAct::HAZARD},{"ZONA",VmAct::HAZARD},
        {"ATTRACT",VmAct::PULL},{"GRAB",VmAct::PULL},{"HOOK",VmAct::PULL},{"ATTIRA",VmAct::PULL},{"UNCINO",VmAct::PULL},
        {"REPEL",VmAct::PUSH},{"KNOCKBACK",VmAct::PUSH},{"RESPINGI",VmAct::PUSH},{"SPINGI",VmAct::PUSH},
        {"MOVE_TO",VmAct::SET_POS},{"SETPOS",VmAct::SET_POS},{"POSIZIONE",VmAct::SET_POS},{"SETVEL",VmAct::SET_VEL},{"SET_VELOCITY",VmAct::SET_VEL},{"VELOCITA",VmAct::SET_VEL},
        {"TEXT",VmAct::DRAW_FX},{"SAY",VmAct::DRAW_FX},{"FX",VmAct::DRAW_FX},{"TESTO",VmAct::DRAW_FX},
        {"BEAM",VmAct::ULTRA_BEAM},{"ULTRA",VmAct::ULTRA_BEAM},{"MEGA_BEAM",VmAct::ULTRA_BEAM},{"RAGGIO_ULTRA",VmAct::ULTRA_BEAM},{"RAGGIO",VmAct::ULTRA_BEAM},
        {"LIFESTEAL",VmAct::STEAL_HP},{"DRAIN",VmAct::STEAL_HP},{"VAMPIRE",VmAct::STEAL_HP},{"RUBA_VITA",VmAct::STEAL_HP},
        {"COPY_ABILITY",VmAct::STEAL_ABILITY},{"STEAL_SKILL",VmAct::STEAL_ABILITY},{"COPY",VmAct::STEAL_ABILITY},{"RUBA_ABILITA",VmAct::STEAL_ABILITY},
        {"LASER_BEAM",VmAct::LASER},{"RAY",VmAct::LASER},{"DEAL_DAMAGE",VmAct::DAMAGE},{"STRIKE",VmAct::DAMAGE},{"HURT",VmAct::DAMAGE},{"DANNO",VmAct::DAMAGE},
        {"HEAL_SELF",VmAct::HEAL},{"REGEN",VmAct::HEAL},{"CURA",VmAct::HEAL},
        {"BUFF",VmAct::ADD_STAT},{"STAT",VmAct::ADD_STAT},{"MODIFY_STAT",VmAct::ADD_STAT},{"POTENZIA",VmAct::ADD_STAT},{"VAR",VmAct::SET_VAR},{"SET",VmAct::SET_VAR},{"VARIABILE",VmAct::SET_VAR},
        {"METEORA",VmAct::METEOR},{"METEORE",VmAct::METEOR},{"FULMINE",VmAct::CHAIN_LIGHTNING},{"FULMINI",VmAct::CHAIN_LIGHTNING},{"LIGHTNING",VmAct::CHAIN_LIGHTNING},
        {"SCUDO_ESPLOSIVO",VmAct::SHIELD_BURST},{"AURA_VAMPIRA",VmAct::VAMPIRIC_AURA},{"AURA",VmAct::VAMPIRIC_AURA},{"LAME",VmAct::ORBIT_SAW},{"SEGHE",VmAct::ORBIT_SAW},
        {"MAGNETE",VmAct::MAGNET_FIELD},{"MAGNET",VmAct::MAGNET_FIELD},{"CONFUSIONE",VmAct::CONFUSE},{"SCAMBIA",VmAct::SWAP_POS},{"SWAP",VmAct::SWAP_POS},
        {"GIGANTE",VmAct::GIANT_MODE},{"GIANT",VmAct::GIANT_MODE},{"CLONE_SPECCHIO",VmAct::MIRROR_CLONE},{"MIRROR",VmAct::MIRROR_CLONE},
        {"MISSILI",VmAct::HOMING_MISSILE},{"MISSILE",VmAct::HOMING_MISSILE},{"PURIFICA",VmAct::CLEANSE_HEAL},{"CLEANSE",VmAct::CLEANSE_HEAL}
    };
    for (const auto& e : al) if (u==e.a) { out=e.v; return true; }
    bool digits=true; for (char c:u) if (!std::isdigit((unsigned char)c)) digits=false;
    if (digits) { int n=std::atoi(u.c_str()); if (n>=0&&n<42) { out=(VmAct)n; return true; } }
    return false;
}
static bool TryTrig(const std::string& raw, VmTrig& out) {
    std::string u=NormName(raw); if (u.empty()) return false;
    for (int i=0;i<10;i++) if (u==VmTrigName((VmTrig)i)) { out=(VmTrig)i; return true; }
    static const struct { const char* a; VmTrig v; } al[] = {
        {"START",VmTrig::ON_START},{"ROUND_START",VmTrig::ON_START},{"INIT",VmTrig::ON_START},{"ALL_INIZIO",VmTrig::ON_START},{"INIZIO",VmTrig::ON_START},
        {"TIMER",VmTrig::EVERY},{"INTERVAL",VmTrig::EVERY},{"OGNI",VmTrig::EVERY},{"REPEAT",VmTrig::EVERY},
        {"FRAME",VmTrig::ON_FRAME},{"ALWAYS",VmTrig::ON_FRAME},{"SEMPRE",VmTrig::ON_FRAME},{"TICK",VmTrig::ON_FRAME},
        {"ON_BOUNCE",VmTrig::ON_WALL},{"WALL",VmTrig::ON_WALL},{"SUL_MURO",VmTrig::ON_WALL},{"MURO",VmTrig::ON_WALL},{"RIMBALZO",VmTrig::ON_WALL},
        {"ON_COLLIDE",VmTrig::ON_HIT},{"ON_CONTACT",VmTrig::ON_HIT},{"AL_COLPO",VmTrig::ON_HIT},{"COLPO",VmTrig::ON_HIT},
        {"ON_DAMAGE",VmTrig::ON_HURT},{"SE_COLPITA",VmTrig::ON_HURT},{"COLPITA",VmTrig::ON_HURT},
        {"KILL",VmTrig::ON_KILL},{"SE_UCCIDE",VmTrig::ON_KILL},{"UCCIDE",VmTrig::ON_KILL},
        {"CONDITION",VmTrig::WHEN},{"IF",VmTrig::WHEN},{"QUANDO",VmTrig::WHEN},
        {"PROJ_HIT",VmTrig::ON_PROJ_HIT},{"COLPO_PROIETTILE",VmTrig::ON_PROJ_HIT},{"SE_COLPISCE_SPARO",VmTrig::ON_PROJ_HIT},
        {"SHIELD_BREAK",VmTrig::ON_SHIELD_BREAK},{"ROTTURA_SCUDO",VmTrig::ON_SHIELD_BREAK}
    };
    for (const auto& e : al) if (u==e.a) { out=e.v; return true; }
    return false;
}

static std::string Upper(std::string s) { for (char& c:s) c=(char)std::toupper((unsigned char)c); return s; }
static std::string CleanLine(std::string l) {
    l=Trim(l);
    if (!l.empty() && l[0]=='#') return "";
    for (;;) {
        size_t before=l.size();
        while (!l.empty() && (l[0]=='*'||l[0]=='-'||l[0]=='#'||l[0]=='>'||l[0]=='`'||l[0]==' ')) l.erase(0,1);
        if (l.size()>=3 && (unsigned char)l[0]==0xE2 && (unsigned char)l[1]==0x80 && (unsigned char)l[2]==0xA2) l.erase(0,3);
        size_t d=0; while (d<l.size() && std::isdigit((unsigned char)l[d])) d++;
        if (d>0 && d<3 && d<l.size() && (l[d]=='.'||l[d]==')') && d+1<l.size() && l[d+1]==' ') l.erase(0,d+1);
        if (l.size()==before) break;
    }
    size_t c=l.find(':');
    if (c!=std::string::npos) { std::string k=l.substr(0,c), rest=l.substr(c); k.erase(std::remove(k.begin(),k.end(),'*'),k.end()); l=k+rest; }
    return Trim(l);
}
static std::string StripQuotes(std::string v) {
    v=Trim(v); while (!v.empty() && (v.front()=='"'||v.front()=='\''||v.front()=='*')) v.erase(0,1);
    while (!v.empty() && (v.back()=='"'||v.back()=='\''||v.back()=='*')) v.pop_back();
    return Trim(v);
}
static bool KnownStyle(const std::string& s) {
    static const char* st[]={"none","blade","axe","spear","mg","orbit","cactus","lightwing","shackles","zone","crown","halo","horns","shield_ring","saw","staff"};
    for (const char* x:st) if (s==x) return true; return false;
}

static std::string MapParamKey(const std::string& raw) {
    std::string k = raw; for (char& c : k) c = (char)std::tolower((unsigned char)c);
    if (k=="danno"||k=="valore"||k=="val"||k=="cura") return "amt";
    if (k=="quantita"||k=="numero"||k=="count") return "cnt";
    if (k=="durata"||k=="secondi") return "dur";
    if (k=="raggio"||k=="grossezza"||k=="radius") return "rad";
    if (k=="velocita"||k=="forza"||k=="speed") return "spd";
    if (k=="angolo"||k=="angle") return "ang";
    if (k=="rimbalzi"||k=="bounces") return "bnc";
    if (k=="insegue"||k=="homing") return "home";
    if (k=="trapassa") return "pierce";
    if (k=="segue") return "track";
    if (k=="una_volta") return "once";
    if (k=="ripeti"||k=="repeat") return "rep";
    if (k=="ignora_scudo") return "ign";
    if (k=="bersaglio") return "target";
    if (k=="tipo"||k=="stat"||k=="testo") return "str";
    if (k=="larghezza") return "w";
    if (k=="altezza") return "h";
    if (k=="condizione") return "cond";
    if (k=="intervallo") return "int";
    return k;
}

static void ApplyRuleKV(ScriptRule& r, const std::string& rawK, const std::string& v, bool& haveAct, bool& badRule, std::vector<std::string>& warns) {
    std::string k = MapParamKey(rawK);
    if (k=="trig") { VmTrig t; if (TryTrig(v,t)) r.trig=t; else { badRule=true; warns.push_back("trigger sconosciuto '"+v+"'"); } }
    else if (k=="act") { VmAct a; if (TryAct(v,a)) { r.act=a; haveAct=true; } else { badRule=true; warns.push_back("azione sconosciuta '"+v+"'"); } }
    else if (k=="cond") r.cond=v; else if (k=="int") r.interval=v;
    else if (k=="amt") r.amt=v; else if (k=="dur") r.dur=v; else if (k=="cnt") r.cnt=v;
    else if (k=="x") r.x=v; else if (k=="y") r.y=v; else if (k=="ang") r.ang=v;
    else if (k=="spd") r.spd=v; else if (k=="rad") r.rad=v; else if (k=="w") r.w=v; else if (k=="h") r.h=v;
    else if (k=="target") r.target=v; else if (k=="str") r.strArg=v;
    else if (k=="var") r.varIdx=std::max(0,std::min(5,std::atoi(v.c_str())));
    else if (k=="bnc") r.bnc=std::max(0,std::min(12,std::atoi(v.c_str())));
    else if (k=="rep") r.repeat=std::max(1,std::min(30,std::atoi(v.c_str())));
    else if (k=="home") r.homing=(v=="true"||v=="True"||std::atoi(v.c_str())!=0);
    else if (k=="pierce") r.pierce=(v=="true"||v=="True"||std::atoi(v.c_str())!=0);
    else if (k=="once") r.once=(v=="true"||v=="True"||std::atoi(v.c_str())!=0);
    else if (k=="track") r.track=(v=="true"||v=="True"||std::atoi(v.c_str())!=0);
    else if (k=="ign") r.ignoreShield=(v=="true"||v=="True"||std::atoi(v.c_str())!=0);
}

static bool TryParsePythonRule(const std::string& line, ScriptRule& out, std::vector<std::string>& warns) {
    size_t col = std::string::npos; int par = 0; bool inQ = false; char q = 0;
    for (size_t i = 0; i < line.size(); i++) {
        char c = line[i];
        if (inQ) { if (c == q) inQ = false; continue; }
        if (c == '"' || c == '\'') { inQ = true; q = c; continue; }
        if (c == '(') par++; else if (c == ')' && par > 0) par--;
        else if (c == ':' && par == 0) { col = i; break; }
    }
    if (col == std::string::npos) return false;
    std::string left = Trim(line.substr(0, col)), right = Trim(line.substr(col + 1));
    if (right.empty()) return false;
    std::string trigName = left, trigArgs;
    size_t lp = left.find('('), rp = left.rfind(')');
    if (lp != std::string::npos && rp != std::string::npos && rp > lp) {
        trigName = Trim(left.substr(0, lp)); trigArgs = Trim(left.substr(lp + 1, rp - lp - 1));
    }
    VmTrig trig; if (!TryTrig(trigName, trig)) return false;
    out = ScriptRule{}; out.trig = trig;
    std::string actName = right, actArgs;
    size_t alp = right.find('('), arp = right.rfind(')');
    if (alp != std::string::npos && arp != std::string::npos && arp > alp) {
        actName = Trim(right.substr(0, alp)); actArgs = Trim(right.substr(alp + 1, arp - alp - 1));
    }
    VmAct act; if (!TryAct(actName, act)) { warns.push_back("azione sconosciuta '" + actName + "'"); return false; }
    out.act = act;
    if (Upper(NormName(actName)) == "FERMA_TEMPO") out.amt = "0";
    if (!trigArgs.empty()) {
        if (trigArgs.find('=') != std::string::npos) {
            bool dummyA = true, bad = false;
            for (const auto& kv : SplitKV(trigArgs)) ApplyRuleKV(out, kv.first, kv.second, dummyA, bad, warns);
        } else {
            std::string v = StripQuotes(trigArgs);
            if (trig == VmTrig::EVERY) out.interval = v; else if (trig == VmTrig::WHEN) out.cond = v;
        }
    }
    if (!actArgs.empty()) {
        bool dummyA = true, bad = false;
        for (const auto& kv : SplitKV(actArgs)) ApplyRuleKV(out, kv.first, kv.second, dummyA, bad, warns);
    }
    return true;
}

ParsedBallScript ParseAIScript(const std::string& raw) {
    ParsedBallScript res; std::istringstream iss(raw); std::string line;
    while (std::getline(iss, line)) {
        line=CleanLine(line); if (line.empty()) continue;
        ScriptRule pyRule;
        if (TryParsePythonRule(line, pyRule, res.warnings)) { if (res.rules.size() < 32) res.rules.push_back(pyRule); continue; }
        std::string key, val;
        size_t c = line.find(':'), eq = line.find('=');
        if (c != std::string::npos && (eq == std::string::npos || c < eq)) {
            key = Upper(Trim(line.substr(0, c))); val = Trim(line.substr(c + 1));
        } else if (eq != std::string::npos) {
            key = Upper(Trim(line.substr(0, eq))); val = Trim(line.substr(eq + 1));
            if (key.rfind("BALL.", 0) == 0) key = key.substr(5);
        } else continue;

        while (!key.empty() && (std::isdigit((unsigned char)key.back())||key.back()==' ')) key.pop_back();
        if (key=="CHAT"||key=="DESCRIZIONE"||key=="DESC") res.chatMsg=StripQuotes(val);
        else if (key=="NAME"||key=="NOME") { res.name=StripQuotes(val); if (res.name.size()>26) { size_t k=26; while (k>0 && ((unsigned char)res.name[k]&0xC0)==0x80) k--; res.name.resize(k); } }
        else if (key=="RARITY"||key=="RARITA") res.rarity=ParseRarityName(StripQuotes(val));
        else if (key=="HP"||key=="VITA") res.hp=std::max(50,std::min(2000,std::atoi(val.c_str())));
        else if (key=="DMG"||key=="DANNO") res.dmg=std::max(0,std::min(500,std::atoi(val.c_str())));
        else if (key=="SPEED"||key=="VELOCITA") res.speed=std::max(0.2f,std::min(5.0f,std::strtof(val.c_str(),nullptr)));
        else if (key=="REGEN"||key=="RIGENERAZIONE") res.regen=std::max(0.0f,std::min(200.0f,std::strtof(val.c_str(),nullptr)));
        else if (key=="POWER"||key=="POTENZA") res.power=std::max(0.2f,std::min(5.0f,std::strtof(val.c_str(),nullptr)));
        else if (key=="SHIELD"||key=="SCUDO") res.shield=std::max(0,std::min(5000,std::atoi(val.c_str())));
        else if (key=="REFLECT"||key=="RIFLESSO") res.reflect=std::max(0,std::min(500,std::atoi(val.c_str())));
        else if (key=="LIFESTEAL"||key=="RUBAVITA") res.lifesteal=std::max(0.0f,std::min(200.0f,std::strtof(val.c_str(),nullptr)));
        else if (key=="SIZE"||key=="TAGLIA") res.size=std::max(0.3f,std::min(3.5f,std::strtof(val.c_str(),nullptr)));
        else if (key=="STYLE"||key=="STILE") { std::string st=StripQuotes(val); for(char& ch:st) ch=(char)std::tolower((unsigned char)ch); res.style=KnownStyle(st)?st:"none"; }
        else if (key=="PATTERN"||key=="MOTIVO") res.pattern=std::max(0,std::min(4,std::atoi(val.c_str())));
        else if (key=="TRAIL"||key=="SCIA") res.trailStyle=std::max(0,std::min(5,std::atoi(val.c_str())));
        else if (key=="CONTACT"||key=="CONTATTO") res.contactMode=std::max(0,std::min(2,std::atoi(val.c_str())));
        else if (key=="COLOR"||key=="COLORE") {
            std::string v=val; for(char& ch:v) if(!std::isdigit((unsigned char)ch)) ch=' ';
            int r=34,g=211,b=238; std::istringstream cs(v);
            if (cs>>r>>g>>b) res.color={(unsigned char)std::max(0,std::min(255,r)),(unsigned char)std::max(0,std::min(255,g)),(unsigned char)std::max(0,std::min(255,b)),255};
        } else if (key=="ACCENT"||key=="ACCENTO") {
            std::string v=val; for(char& ch:v) if(!std::isdigit((unsigned char)ch)) ch=' ';
            int r=255,g=255,b=255; std::istringstream cs(v);
            if (cs>>r>>g>>b) res.accentColor={(unsigned char)std::max(0,std::min(255,r)),(unsigned char)std::max(0,std::min(255,g)),(unsigned char)std::max(0,std::min(255,b)),255};
        } else if (key=="RULE" && res.rules.size()<32) {
            ScriptRule r; bool badRule=false, haveAct=false;
            for (const auto& kv : SplitKV(val)) ApplyRuleKV(r, kv.first, kv.second, haveAct, badRule, res.warnings);
            if (!haveAct && !badRule) { badRule=true; res.warnings.push_back("regola senza azione"); }
            if (!badRule) res.rules.push_back(r);
        }
    }
    res.ok = !res.rules.empty();
    return res;
}

static std::string Q(const std::string& s) { std::string out="\""; for(char c:s){if(c=='"')out.push_back('\'');else if(c!='\n'&&c!='\r')out.push_back(c);} out.push_back('"'); return out; }
std::string SerializeScriptRules(const std::vector<ScriptRule>& rules) {
    std::ostringstream os;
    for (const auto& r : rules) {
        os<<"RULE: trig="<<VmTrigName(r.trig)<<" act="<<VmActName(r.act)<<" cond="<<Q(r.cond)<<" int="<<Q(r.interval)
          <<" amt="<<Q(r.amt)<<" dur="<<Q(r.dur)<<" cnt="<<Q(r.cnt)<<" x="<<Q(r.x)<<" y="<<Q(r.y)<<" ang="<<Q(r.ang)
          <<" spd="<<Q(r.spd)<<" rad="<<Q(r.rad)<<" w="<<Q(r.w)<<" h="<<Q(r.h)<<" target="<<Q(r.target)<<" str="<<Q(r.strArg)
          <<" var="<<r.varIdx<<" bnc="<<r.bnc<<" rep="<<r.repeat<<" home="<<(r.homing?1:0)<<" pierce="<<(r.pierce?1:0)
          <<" once="<<(r.once?1:0)<<" track="<<(r.track?1:0)<<" ign="<<(r.ignoreShield?1:0)<<"\n";
    }
    return os.str();
}
std::vector<ScriptRule> DeserializeScriptRules(const std::string& block) { return ParseAIScript(block).rules; }

static std::string QuoteVal(const std::string& v) { std::string o="\""; for (char c : v) { if (c=='"') o+="'"; else o.push_back(c); } return o+"\""; }

std::string RulesToText(const std::vector<ScriptRule>& rules) {
    const ScriptRule d; std::string out;
    for (const auto& r : rules) {
        out += std::string("RULE: trig=")+VmTrigName(r.trig)+" act="+VmActName(r.act);
        auto S=[&](const char* k,const std::string& v,const std::string& dv){ if (v!=dv) out+=std::string(" ")+k+"="+QuoteVal(v); };
        S("cond",r.cond,d.cond); S("int",r.interval,d.interval); S("amt",r.amt,d.amt); S("dur",r.dur,d.dur); S("cnt",r.cnt,d.cnt);
        S("x",r.x,d.x); S("y",r.y,d.y); S("ang",r.ang,d.ang); S("spd",r.spd,d.spd); S("rad",r.rad,d.rad); S("w",r.w,d.w); S("h",r.h,d.h);
        S("target",r.target,d.target); S("str",r.strArg,d.strArg);
        auto I=[&](const char* k,int v,int dv){ if (v!=dv) out+=std::string(" ")+k+"=\""+std::to_string(v)+"\""; };
        I("var",r.varIdx,d.varIdx); I("bnc",r.bnc,d.bnc); I("rep",r.repeat,d.repeat);
        auto B=[&](const char* k,bool v,bool dv){ if (v!=dv) out+=std::string(" ")+k+"=\""+(v?"1":"0")+"\""; };
        B("home",r.homing,d.homing); B("pierce",r.pierce,d.pierce); B("once",r.once,d.once); B("track",r.track,d.track); B("ign",r.ignoreShield,d.ignoreShield);
        out+="\n";
    }
    return out;
}

std::string RulesToPython(const std::vector<ScriptRule>& rules) {
    const ScriptRule d; std::string out;
    for (const auto& r : rules) {
        std::string tn = "ogni(" + r.interval;
        if (r.trig == VmTrig::ON_START) tn = "all_inizio(";
        else if (r.trig == VmTrig::ON_FRAME) tn = "sempre(";
        else if (r.trig == VmTrig::ON_WALL) tn = "sul_muro(";
        else if (r.trig == VmTrig::ON_HIT) tn = "al_colpo(";
        else if (r.trig == VmTrig::ON_HURT) tn = "se_colpita(";
        else if (r.trig == VmTrig::ON_KILL) tn = "se_uccide(";
        else if (r.trig == VmTrig::WHEN) tn = "quando(" + QuoteVal(r.cond);
        else if (r.trig == VmTrig::ON_PROJ_HIT) tn = "colpo_proiettile(";
        else if (r.trig == VmTrig::ON_SHIELD_BREAK) tn = "rottura_scudo(";
        if (r.once) { if (tn.back() != '(') tn += ", "; tn += "una_volta=1"; }
        if (r.trig != VmTrig::WHEN && r.cond != d.cond) { if (tn.back() != '(') tn += ", "; tn += "cond=" + QuoteVal(r.cond); }
        tn += ")";
        std::string an = VmActName(r.act); for (char& c : an) c = (char)std::tolower((unsigned char)c);
        std::vector<std::string> args;
        auto addS = [&](const char* k, const std::string& v, const std::string& dv) { if (v != dv) args.push_back(std::string(k) + "=" + QuoteVal(v)); };
        addS("danno", r.amt, d.amt); addS("quantita", r.cnt, d.cnt); addS("durata", r.dur, d.dur);
        addS("raggio", r.rad, d.rad); addS("velocita", r.spd, d.spd); addS("angolo", r.ang, d.ang);
        addS("x", r.x, d.x); addS("y", r.y, d.y); addS("larghezza", r.w, d.w); addS("altezza", r.h, d.h);
        addS("bersaglio", r.target, d.target); addS("tipo", r.strArg, d.strArg);
        if (r.varIdx != d.varIdx) args.push_back("var=" + std::to_string(r.varIdx));
        if (r.bnc != d.bnc) args.push_back("rimbalzi=" + std::to_string(r.bnc));
        if (r.repeat != d.repeat) args.push_back("ripeti=" + std::to_string(r.repeat));
        if (r.homing != d.homing) args.push_back("insegue=1");
        if (r.pierce != d.pierce) args.push_back("trapassa=1");
        if (r.track != d.track) args.push_back("segue=0");
        if (r.ignoreShield != d.ignoreShield) args.push_back("ignora_scudo=1");
        out += tn + ": " + an + "(";
        for (size_t i = 0; i < args.size(); i++) { if (i) out += ", "; out += args[i]; }
        out += ")\n";
    }
    return out;
}

std::string RuleSummary(const ScriptRule& r) {
    std::string t;
    switch (r.trig) {
        case VmTrig::ON_START: t="All'inizio"; break;
        case VmTrig::EVERY: t="Ogni "+r.interval+"s"; break;
        case VmTrig::ON_FRAME: t="Sempre"; break;
        case VmTrig::ON_WALL: t="Sul muro"; break;
        case VmTrig::ON_HIT: t="Al colpo"; break;
        case VmTrig::ON_HURT: t="Se colpita"; break;
        case VmTrig::ON_KILL: t="Se uccide"; break;
        case VmTrig::WHEN: t="Quando "+r.cond; break;
        case VmTrig::ON_PROJ_HIT: t="Sparo colpisce"; break;
        case VmTrig::ON_SHIELD_BREAK: t="Scudo rotto"; break;
        default: t="Regola"; break;
    }
    t += "  >  "; t += VmActName(r.act);
    if (r.once) t += "  (1 volta)";
    return t;
}