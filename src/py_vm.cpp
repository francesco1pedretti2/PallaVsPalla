#include "py_vm.hpp"
#include "game.hpp"
#include "pocketpy.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static bool g_inited = false;
static std::string g_lastErr;
static int g_pyDepth = 0;

struct PyCtx {
    ArenaMatch* match = nullptr;
    int idx = -1;
    int foeIdx = -1;
    const GameAudio* audio = nullptr;
    bool soundOn = false;
};
static PyCtx g_ctx;
static std::vector<bool> g_hasPy;
static std::vector<bool> g_pyBroken;

static std::string GrabExc() {
    char* msg = py_formatexc();
    std::string out = msg ? std::string(msg) : "Errore Python sconosciuto";
    if (msg) std::free(msg);
    py_clearexc(nullptr);
    return out;
}

static float ArgFloat(py_Ref a, float defVal) {
    if (!a || py_isnone(a)) return defVal;
    double d = 0.0;
    if (py_castfloat(a, &d)) return (float)d;
    py_clearexc(nullptr);
    return defVal;
}
static int ArgInt(py_Ref a, int defVal) {
    return (int)std::lround(ArgFloat(a, (float)defVal));
}
static bool ArgBool(py_Ref a, bool defVal) {
    if (!a || py_isnone(a)) return defVal;
    return py_tobool(a);
}
static std::string ArgStr(py_Ref a, const char* defVal) {
    if (!a || py_isnone(a)) return defVal;
    const char* s = py_tostr(a);
    return s ? std::string(s) : std::string(defVal);
}
static std::string FmtF(float v) {
    char b[32]; std::snprintf(b, sizeof(b), "%.4f", v); return b;
}

static bool RunAct(const ScriptRule& r) {
    if (g_ctx.match && g_ctx.idx >= 0) g_ctx.match->ExecRuleDirect(g_ctx.idx, r, g_ctx.foeIdx, g_ctx.audio, g_ctx.soundOn);
    py_newnone(py_retval());
    return true;
}

static bool fn_damage(int argc, py_StackRef argv) {
    (void)argc; ScriptRule r; r.act = VmAct::DAMAGE;
    r.amt = FmtF(ArgFloat(py_arg(0), 10.0f));
    r.target = ArgStr(py_arg(1), "nearest");
    r.ignoreShield = ArgBool(py_arg(2), false);
    return RunAct(r);
}
static bool fn_heal(int argc, py_StackRef argv) { (void)argc; ScriptRule r; r.act = VmAct::HEAL; r.amt = FmtF(ArgFloat(py_arg(0), 10.0f)); return RunAct(r); }
static bool fn_steal_hp(int argc, py_StackRef argv) { (void)argc; ScriptRule r; r.act = VmAct::STEAL_HP; r.amt = FmtF(ArgFloat(py_arg(0), 8.0f)); return RunAct(r); }
static bool fn_add_shield(int argc, py_StackRef argv) { (void)argc; ScriptRule r; r.act = VmAct::ADD_STAT; r.strArg = "shield"; r.amt = FmtF(ArgFloat(py_arg(0), 20.0f)); return RunAct(r); }
static bool fn_add_stat(int argc, py_StackRef argv) { (void)argc; ScriptRule r; r.act = VmAct::ADD_STAT; r.strArg = ArgStr(py_arg(0), "dmg"); r.amt = FmtF(ArgFloat(py_arg(1), 1.0f)); return RunAct(r); }
static bool fn_spawn_proj(int argc, py_StackRef argv) {
    (void)argc; float ang = ArgFloat(py_arg(0), -999.0f);
    std::string kind = ArgStr(py_arg(8), "");
    ScriptRule r; r.act = (kind == "missile") ? VmAct::HOMING_MISSILE : VmAct::PROJ;
    r.ang = (ang < -900.0f) ? "angle" : FmtF(ang);
    r.spd = FmtF(ArgFloat(py_arg(1), 13.5f));
    r.amt = FmtF(ArgFloat(py_arg(2), 8.0f));
    r.rad = FmtF(ArgFloat(py_arg(3), 0.26f));
    r.bnc = ArgInt(py_arg(4), 0);
    r.homing = ArgBool(py_arg(5), false);
    r.pierce = ArgBool(py_arg(6), false);
    r.cnt = std::to_string(std::max(1, ArgInt(py_arg(7), 1)));
    r.strArg = kind;
    return RunAct(r);
}
static bool fn_laser(int argc, py_StackRef argv) {
    (void)argc; float ang = ArgFloat(py_arg(0), -999.0f);
    ScriptRule r; r.act = VmAct::LASER; r.ang = (ang < -900.0f) ? "angle" : FmtF(ang);
    r.amt = FmtF(ArgFloat(py_arg(1), 9.0f)); r.bnc = ArgInt(py_arg(2), 2); r.cnt = std::to_string(std::max(1, ArgInt(py_arg(3), 1)));
    return RunAct(r);
}
static bool fn_ultra_beam(int argc, py_StackRef argv) {
    (void)argc; float ang = ArgFloat(py_arg(4), -999.0f);
    ScriptRule r; r.act = VmAct::ULTRA_BEAM;
    r.amt = FmtF(ArgFloat(py_arg(0), 4.0f)); r.dur = FmtF(ArgFloat(py_arg(1), 2.5f));
    r.bnc = ArgInt(py_arg(2), 1); r.track = ArgBool(py_arg(3), true); r.ang = (ang < -900.0f) ? "angle" : FmtF(ang);
    return RunAct(r);
}
static bool fn_black_hole(int argc, py_StackRef argv) {
    (void)argc; float x = ArgFloat(py_arg(0), -999.0f), y = ArgFloat(py_arg(1), -999.0f);
    ScriptRule r; r.act = VmAct::BLACK_HOLE;
    r.x = (x < -900.0f) ? "ex" : FmtF(x); r.y = (y < -900.0f) ? "ey" : FmtF(y);
    r.dur = FmtF(ArgFloat(py_arg(2), 3.0f)); r.rad = FmtF(ArgFloat(py_arg(3), 3.0f));
    r.spd = FmtF(ArgFloat(py_arg(4), 13.0f)); r.amt = FmtF(ArgFloat(py_arg(5), 5.0f));
    return RunAct(r);
}
static bool fn_wall(int argc, py_StackRef argv) {
    (void)argc; ScriptRule r; r.act = VmAct::WALL_BARRIER;
    r.x = FmtF(ArgFloat(py_arg(0), 0.0f)); r.y = FmtF(ArgFloat(py_arg(1), 0.0f));
    r.w = FmtF(ArgFloat(py_arg(2), 3.5f)); r.h = FmtF(ArgFloat(py_arg(3), 0.8f));
    r.dur = FmtF(ArgFloat(py_arg(4), 3.0f)); r.bnc = ArgBool(py_arg(5), true) ? 1 : 0;
    return RunAct(r);
}
static bool fn_gravity(int argc, py_StackRef argv) {
    (void)argc; ScriptRule r; r.act = VmAct::GRAVITY_FLIP;
    r.x = FmtF(ArgFloat(py_arg(0), 0.0f)); r.y = FmtF(ArgFloat(py_arg(1), 9.0f));
    r.dur = FmtF(ArgFloat(py_arg(2), 2.5f)); r.target = ArgBool(py_arg(3), false) ? "all" : "nearest";
    return RunAct(r);
}
static bool fn_time_scale(int argc, py_StackRef argv) {
    (void)argc; ScriptRule r; r.act = VmAct::TIME_SCALE;
    r.amt = FmtF(ArgFloat(py_arg(0), 0.0f)); r.dur = FmtF(ArgFloat(py_arg(1), 2.0f));
    r.target = ArgBool(py_arg(2), false) ? "all" : "nearest";
    return RunAct(r);
}
static bool fn_teleport(int argc, py_StackRef argv) {
    (void)argc; float x = ArgFloat(py_arg(0), -999.0f), y = ArgFloat(py_arg(1), -999.0f);
    bool behind = ArgBool(py_arg(2), false);
    ScriptRule r; r.act = VmAct::TELEPORT; r.target = behind ? "behind" : "nearest";
    r.x = (x < -900.0f) ? "rand(-5,5)" : FmtF(x); r.y = (y < -900.0f) ? "rand(-5,5)" : FmtF(y);
    return RunAct(r);
}
static bool fn_swap_pos(int argc, py_StackRef argv) { (void)argc; (void)argv; ScriptRule r; r.act = VmAct::SWAP_POS; return RunAct(r); }
static bool fn_dash(int argc, py_StackRef argv) { (void)argc; float a = ArgFloat(py_arg(0), -999.0f); ScriptRule r; r.act = VmAct::DASH; r.ang = (a < -900.0f) ? "angle" : FmtF(a); r.spd = FmtF(ArgFloat(py_arg(1), 16.0f)); return RunAct(r); }
static bool fn_stun(int argc, py_StackRef argv) { (void)argc; ScriptRule r; r.act = VmAct::STUN; r.dur = FmtF(ArgFloat(py_arg(0), 1.0f)); r.target = ArgBool(py_arg(1), false) ? "self" : "nearest"; return RunAct(r); }
static bool fn_slow(int argc, py_StackRef argv) { (void)argc; ScriptRule r; r.act = VmAct::SLOW; r.dur = FmtF(ArgFloat(py_arg(0), 1.5f)); r.target = ArgBool(py_arg(1), false) ? "self" : "nearest"; return RunAct(r); }
static bool fn_confuse(int argc, py_StackRef argv) { (void)argc; ScriptRule r; r.act = VmAct::CONFUSE; r.dur = FmtF(ArgFloat(py_arg(0), 2.0f)); return RunAct(r); }
static bool fn_poison(int argc, py_StackRef argv) { (void)argc; ScriptRule r; r.act = VmAct::POISON; r.amt = FmtF(ArgFloat(py_arg(0), 5.0f)); r.dur = FmtF(ArgFloat(py_arg(1), 4.0f)); return RunAct(r); }
static bool fn_explode(int argc, py_StackRef argv) { (void)argc; ScriptRule r; r.act = VmAct::EXPLODE; r.amt = FmtF(ArgFloat(py_arg(0), 14.0f)); r.rad = FmtF(ArgFloat(py_arg(1), 3.0f)); return RunAct(r); }
static bool fn_shockwave(int argc, py_StackRef argv) { (void)argc; ScriptRule r; r.act = VmAct::SHOCKWAVE; r.amt = FmtF(ArgFloat(py_arg(0), 10.0f)); r.rad = FmtF(ArgFloat(py_arg(1), 3.5f)); return RunAct(r); }
static bool fn_meteor(int argc, py_StackRef argv) {
    (void)argc; float x = ArgFloat(py_arg(3), -999.0f), y = ArgFloat(py_arg(4), -999.0f);
    ScriptRule r; r.act = VmAct::METEOR; r.cnt = std::to_string(std::max(1, ArgInt(py_arg(0), 3)));
    r.amt = FmtF(ArgFloat(py_arg(1), 11.0f)); r.rad = FmtF(ArgFloat(py_arg(2), 2.5f));
    r.x = (x < -900.0f) ? "x" : FmtF(x); r.y = (y < -900.0f) ? "ey" : FmtF(y);
    return RunAct(r);
}
static bool fn_chain_lightning(int argc, py_StackRef argv) { (void)argc; ScriptRule r; r.act = VmAct::CHAIN_LIGHTNING; r.amt = FmtF(ArgFloat(py_arg(0), 9.0f)); r.cnt = std::to_string(std::max(1, ArgInt(py_arg(1), 3))); r.dur = FmtF(ArgFloat(py_arg(2), 0.5f)); return RunAct(r); }
static bool fn_spawn_minion(int argc, py_StackRef argv) { (void)argc; ScriptRule r; r.act = VmAct::SPAWN_MINION; r.cnt = std::to_string(std::max(1, ArgInt(py_arg(0), 1))); r.amt = FmtF(ArgFloat(py_arg(1), 30.0f)); return RunAct(r); }
static bool fn_spawn_turret(int argc, py_StackRef argv) { (void)argc; ScriptRule r; r.act = VmAct::SPAWN_TURRET; r.amt = FmtF(ArgFloat(py_arg(0), 6.0f)); r.dur = FmtF(ArgFloat(py_arg(1), 6.0f)); return RunAct(r); }
static bool fn_hazard(int argc, py_StackRef argv) {
    (void)argc; float x = ArgFloat(py_arg(1), -999.0f), y = ArgFloat(py_arg(2), -999.0f);
    ScriptRule r; r.act = VmAct::HAZARD; r.strArg = ArgStr(py_arg(0), "bomb");
    r.x = (x < -900.0f) ? "ex" : FmtF(x); r.y = (y < -900.0f) ? "ey" : FmtF(y);
    r.rad = FmtF(ArgFloat(py_arg(3), 1.0f)); r.dur = FmtF(ArgFloat(py_arg(4), 3.0f)); r.amt = FmtF(ArgFloat(py_arg(5), 12.0f));
    return RunAct(r);
}
static bool fn_pull(int argc, py_StackRef argv) { (void)argc; ScriptRule r; r.act = VmAct::PULL; r.spd = FmtF(ArgFloat(py_arg(0), 16.0f)); return RunAct(r); }
static bool fn_push(int argc, py_StackRef argv) { (void)argc; ScriptRule r; r.act = VmAct::PUSH; r.spd = FmtF(ArgFloat(py_arg(0), 16.0f)); return RunAct(r); }
static bool fn_magnet(int argc, py_StackRef argv) { (void)argc; ScriptRule r; r.act = VmAct::MAGNET_FIELD; r.rad = FmtF(ArgFloat(py_arg(0), 5.0f)); r.spd = FmtF(ArgFloat(py_arg(1), 16.0f)); return RunAct(r); }
static bool fn_clear_proj(int argc, py_StackRef argv) { (void)argc; (void)argv; ScriptRule r; r.act = VmAct::FREEZE_PROJ; return RunAct(r); }
static bool fn_steal_ability(int argc, py_StackRef argv) { (void)argc; (void)argv; ScriptRule r; r.act = VmAct::STEAL_ABILITY; return RunAct(r); }
static bool fn_cleanse_heal(int argc, py_StackRef argv) { (void)argc; ScriptRule r; r.act = VmAct::CLEANSE_HEAL; r.amt = FmtF(ArgFloat(py_arg(0), 15.0f)); return RunAct(r); }
static bool fn_giant_mode(int argc, py_StackRef argv) { (void)argc; ScriptRule r; r.act = VmAct::GIANT_MODE; r.amt = FmtF(ArgFloat(py_arg(0), 6.0f)); r.dur = FmtF(ArgFloat(py_arg(1), 5.0f)); r.rad = FmtF(ArgFloat(py_arg(2), 1.5f)); return RunAct(r); }
static bool fn_show_text(int argc, py_StackRef argv) { (void)argc; ScriptRule r; r.act = VmAct::DRAW_FX; r.strArg = ArgStr(py_arg(0), "!"); return RunAct(r); }

static void BindApi(py_GlobalRef mod) {
    py_bind(mod, "damage(dmg=10, target='nearest', ignore_shield=False)", fn_damage);
    py_bind(mod, "heal(amt=10)", fn_heal);
    py_bind(mod, "steal_hp(amt=8)", fn_steal_hp);
    py_bind(mod, "add_shield(amt=20)", fn_add_shield);
    py_bind(mod, "add_stat(stat='dmg', amt=1)", fn_add_stat);
    py_bind(mod, "spawn_proj(ang=-999.0, spd=13.5, dmg=8, rad=0.26, bounces=0, homing=False, pierce=False, count=1, kind='')", fn_spawn_proj);
    py_bind(mod, "laser(ang=-999.0, dmg=9, bounces=2, count=1)", fn_laser);
    py_bind(mod, "ultra_beam(dmg=4, dur=2.5, bounces=1, track=True, ang=-999.0)", fn_ultra_beam);
    py_bind(mod, "black_hole(x=-999.0, y=-999.0, dur=3.0, rad=3.0, force=13.0, dmg=5)", fn_black_hole);
    py_bind(mod, "wall(x=0.0, y=0.0, w=3.5, h=0.8, dur=3.0, reflect=True)", fn_wall);
    py_bind(mod, "gravity(gx=0.0, gy=9.0, dur=2.5, affect_all=False)", fn_gravity);
    py_bind(mod, "time_scale(scale=0.0, dur=2.0, affect_all=False)", fn_time_scale);
    py_bind(mod, "teleport(x=-999.0, y=-999.0, behind=False)", fn_teleport);
    py_bind(mod, "swap_pos()", fn_swap_pos);
    py_bind(mod, "dash(ang=-999.0, spd=16.0)", fn_dash);
    py_bind(mod, "stun(dur=1.0, self_target=False)", fn_stun);
    py_bind(mod, "slow(dur=1.5, self_target=False)", fn_slow);
    py_bind(mod, "confuse(dur=2.0)", fn_confuse);
    py_bind(mod, "poison(dps=5.0, dur=4.0)", fn_poison);
    py_bind(mod, "explode(dmg=14, rad=3.0)", fn_explode);
    py_bind(mod, "shockwave(dmg=10, rad=3.5)", fn_shockwave);
    py_bind(mod, "meteor(cnt=3, dmg=11, rad=2.5, x=-999.0, y=-999.0)", fn_meteor);
    py_bind(mod, "chain_lightning(dmg=9, count=3, stun=0.5)", fn_chain_lightning);
    py_bind(mod, "spawn_minion(cnt=1, hp=30)", fn_spawn_minion);
    py_bind(mod, "spawn_turret(dmg=6, dur=6.0)", fn_spawn_turret);
    py_bind(mod, "hazard(kind='bomb', x=-999.0, y=-999.0, rad=1.0, dur=3.0, dmg=12)", fn_hazard);
    py_bind(mod, "pull(force=16.0)", fn_pull);
    py_bind(mod, "push(force=16.0)", fn_push);
    py_bind(mod, "magnet(rad=5.0, force=16.0)", fn_magnet);
    py_bind(mod, "clear_projectiles()", fn_clear_proj);
    py_bind(mod, "steal_ability()", fn_steal_ability);
    py_bind(mod, "cleanse_heal(amt=15)", fn_cleanse_heal);
    py_bind(mod, "giant_mode(dmg_bonus=6, dur=5.0, scale=1.5)", fn_giant_mode);
    py_bind(mod, "show_text(msg='!')", fn_show_text);
}

static const char* kBallPrelude =
    "import math, random\n"
    "from arena import *\n"
    "class _BallObj:\n"
    "    pass\n"
    "_me = _BallObj()\n"
    "_foe = _BallObj()\n"
    "def angle_to(a, b):\n"
    "    return math.atan2(b.y - a.y, b.x - a.x)\n"
    "def dist_to(a, b):\n"
    "    return math.hypot(b.x - a.x, b.y - a.y)\n";

void PyVmInit() {
    if (g_inited) return;
    g_inited = true;
    py_initialize();
    py_GlobalRef api = py_newmodule("arena");
    BindApi(api);
}

void PyVmShutdown() {
    if (!g_inited) return;
    g_inited = false;
    py_finalize();
}

void PyVmResetMatch(ArenaMatch* match) {
    (void)match;
    g_hasPy.clear();
    g_pyBroken.clear();
    g_lastErr.clear();
}

bool PyVmCheckCode(const std::string& code, std::string& errOut) {
    errOut.clear();
    if (code.find_first_not_of(" \n\r\t") == std::string::npos) return true;
    PyVmInit();
    if (!py_compile(code.c_str(), "ball.py", EXEC_MODE, false)) {
        errOut = GrabExc();
        return false;
    }
    return true;
}

std::string PyVmLastError() { return g_lastErr; }

static std::string ModNameFor(int idx) { return "palla_b" + std::to_string(idx); }

bool PyVmLoadBall(ArenaMatch* match, int idx, const std::string& code, std::string& errOut) {
    (void)match;
    if (code.find_first_not_of(" \n\r\t") == std::string::npos) return false;
    PyVmInit();
    if (idx >= (int)g_hasPy.size()) { g_hasPy.resize(idx + 1, false); g_pyBroken.resize(idx + 1, false); }
    g_hasPy[idx] = false; g_pyBroken[idx] = false;
    std::string mn = ModNameFor(idx);
    py_GlobalRef mod = py_newmodule(mn.c_str());
    if (!py_exec(kBallPrelude, "prelude.py", EXEC_MODE, mod)) { errOut = GrabExc(); g_lastErr = errOut; g_pyBroken[idx] = true; return false; }
    if (!py_exec(code.c_str(), "ball.py", EXEC_MODE, mod)) { errOut = GrabExc(); g_lastErr = errOut; g_pyBroken[idx] = true; return false; }
    g_hasPy[idx] = true;
    return true;
}

static void SyncBallObj(py_Ref obj, const ArenaMatch* m, int idx) {
    auto setF = [&](const char* k, float v) { py_newfloat(py_r5(), (double)v); py_setattr(obj, py_name(k), py_r5()); };
    if (idx < 0 || idx >= (int)m->fighters.size()) { setF("hp", 0); setF("max_hp", 100); setF("x", 0); setF("y", 0); return; }
    const Fighter& f = m->fighters[idx];
    setF("hp", (float)f.hp); setF("max_hp", (float)f.maxHp); setF("hppct", 100.0f * f.hp / std::max(1, f.maxHp));
    setF("dmg", (float)(f.def->dmg + f.bonusDmg)); setF("speed", hypotf(f.vel.x, f.vel.y));
    setF("r", f.r); setF("x", f.pos.x); setF("y", f.pos.y); setF("vx", f.vel.x); setF("vy", f.vel.y);
    setF("shield", (float)f.shield); setF("blades", (float)f.blades); setF("look", f.look);
    setF("time", m->time); setF("bounces", (float)f.bounceCount); setF("hits", (float)f.hitCount); setF("hurts", (float)f.hurtCount);
}

void PyVmCall(ArenaMatch* match, int idx, const char* cbName, int otherIdx, float dt, const GameAudio* audio, bool soundOn) {
    if (!g_inited || g_pyDepth >= 3 || idx < 0 || idx >= (int)g_hasPy.size() || !g_hasPy[idx] || g_pyBroken[idx]) return;
    std::string mn = ModNameFor(idx);
    py_GlobalRef mod = py_getmodule(mn.c_str());
    if (!mod) return;
    py_ItemRef fn = py_getdict(mod, py_name(cbName));
    if (!fn || py_isnone(fn)) return;

    int foeIdx = otherIdx;
    if (foeIdx < 0 || foeIdx >= (int)match->fighters.size()) {
        float bd = 1e9f; const Fighter& me = match->fighters[idx];
        for (int j = 0; j < (int)match->fighters.size(); j++) {
            if (match->fighters[j].team != me.team && match->fighters[j].hp > 0) {
                float d = hypotf(match->fighters[j].pos.x - me.pos.x, match->fighters[j].pos.y - me.pos.y);
                if (d < bd) { bd = d; foeIdx = j; }
            }
        }
    }

    py_ItemRef meObj = py_getdict(mod, py_name("_me"));
    py_ItemRef foeObj = py_getdict(mod, py_name("_foe"));
    if (!meObj || !foeObj) return;
    SyncBallObj(meObj, match, idx);
    SyncBallObj(foeObj, match, foeIdx);

    PyCtx prev = g_ctx;
    g_ctx = { match, idx, foeIdx, audio, soundOn };
    g_pyDepth++;

    *py_r0() = *fn;
    *py_r1() = *meObj;
    int argc = 1;
    if (std::strcmp(cbName, "on_start") != 0) { *py_r2() = *foeObj; argc = 2; }
    if (std::strcmp(cbName, "on_update") == 0) { py_newfloat(py_r3(), (double)dt); argc = 3; }

    if (!py_call(py_r0(), argc, py_r1())) {
        g_lastErr = GrabExc();
        g_pyBroken[idx] = true;
    }

    g_pyDepth--;
    g_ctx = prev;
}

const char* PyVmStarterTemplate() {
    return
        "# Vera logica Python 3 (PocketPy)!\n"
        "# Funzioni disponibili: spawn_proj, laser, ultra_beam, black_hole, wall,\n"
        "# gravity, time_scale, teleport, swap_pos, dash, stun, slow, confuse,\n"
        "# poison, explode, shockwave, meteor, chain_lightning, spawn_minion,\n"
        "# spawn_turret, hazard, pull, push, magnet, damage, heal, steal_hp,\n"
        "# add_shield, add_stat, clear_projectiles, steal_ability, cleanse_heal,\n"
        "# giant_mode, show_text, angle_to(a,b), dist_to(a,b)\n\n"
        "def on_start(me):\n"
        "    me.fase = 1\n"
        "    me.timer = 0.0\n\n"
        "def on_update(me, foe, dt):\n"
        "    me.timer += dt\n"
        "    if me.timer >= 2.0:\n"
        "        me.timer = 0.0\n"
        "        base = angle_to(me, foe)\n"
        "        for i in range(-1, 2):\n"
        "            spawn_proj(ang=base + i * 0.25, spd=14, dmg=7, bounces=1)\n"
        "    if me.hp < 50 and me.fase == 1:\n"
        "        me.fase = 2\n"
        "        time_scale(0.0, 2.0)\n"
        "        black_hole(foe.x, foe.y, 3.0, 3.2, 14.0, 5)\n"
        "        show_text('FASE 2!')\n\n"
        "def on_wall(me, foe):\n"
        "    laser(dmg=8, bounces=2)\n";
}