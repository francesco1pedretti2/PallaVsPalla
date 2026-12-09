#ifndef LOCAL_LLM_HPP
#define LOCAL_LLM_HPP
#include "ai_client.hpp"
#include <string>
#include <vector>

void LocalLlmSetDataDir(const std::string& dir);
bool LocalLlmHasModelFile();
bool LocalLlmIsLoaded();
void LocalLlmStartDownload();
bool LocalLlmDownloading();
void LocalLlmDownloadProgress(long long& gotBytes, long long& totalBytes);
std::string LocalLlmStreamPartial();
void LocalLlmCancel();
void LocalLlmShutdown();
AiResult LocalLlmGenerate(const std::vector<ChatTurn>& history, const std::string& curScript);
#endif