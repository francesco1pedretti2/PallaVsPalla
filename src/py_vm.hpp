#ifndef PY_VM_HPP
#define PY_VM_HPP
#include <string>

class ArenaMatch;
struct GameAudio;

void PyVmInit();
void PyVmShutdown();
void PyVmResetMatch(ArenaMatch* match);
bool PyVmLoadBall(ArenaMatch* match, int idx, const std::string& code, std::string& errOut);
void PyVmCall(ArenaMatch* match, int idx, const char* cbName, int otherIdx, float dt, const GameAudio* audio, bool soundOn);
bool PyVmCheckCode(const std::string& code, std::string& errOut);
std::string PyVmLastError();
const char* PyVmStarterTemplate();
#endif