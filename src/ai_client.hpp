#ifndef AI_CLIENT_HPP
#define AI_CLIENT_HPP
#include <string>
#include <vector>

struct ChatTurn {
    bool isUser = true;
    bool isError = false;
    std::string text;
    std::string shown;
};

struct AiResult {
    bool ok = false;
    bool keyProblem = false;
    bool cancelled = false;
    int status = 0;
    std::string text;
    std::string error;
    std::string model;
};

std::string SanitizeApiKey(const std::string& raw);
AiResult GeminiGenerate(const std::string& apiKey, const std::vector<ChatTurn>& history, const std::string& curScript);
AiResult LocalAiGenerate(const std::vector<ChatTurn>& history, const std::string& curScript);
AiResult GeminiCheckKey(const std::string& apiKey);

std::string AiStreamPartial();
void AiBeginRequest();
void AiCancel();
// Modalita': 0 Turbo (lite), 1 Veloce (flash), 2 Accurata (flash + ragionamento), 3 Locale (Offline, 0ms)
void AiSetMode(int mode); int AiGetMode();
void AiSetModel(const std::string& m); std::string AiGetModel(); void AiForgetModel();

void NativeClipboardSet(const std::string& text); std::string NativeClipboardGet();
bool NativeOnline();
void NativeAiJobStarted();
void NativeAiJobFinished(const std::string& title, const std::string& text);
std::string NativeNetDiagnose();
void NativeVibrate(int ms);
void NativeSetRefreshRate(float fps);

bool NativeBtAvailable();
void NativeBtInit();
void NativeBtDiscoverable();
std::string NativeBtPaired();
void NativeBtHost();
void NativeBtConnect(const std::string& mac);
void NativeBtSend(const std::string& msg);
bool NativeBtPoll(std::string& outLine);
std::string NativeBtStatus();
void NativeBtDisconnect();

void OpenNativeInputDialog(const std::string& title, const std::string& initialText);
bool PollNativeInputDialog(std::string& outText);
#endif