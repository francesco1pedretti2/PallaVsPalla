#ifndef AI_CLIENT_HPP
#define AI_CLIENT_HPP
#include <string>
#include <vector>

struct ChatTurn {
    bool isUser = true;
    bool isError = false;   // messaggi di errore: mostrati in chat ma MAI inviati a Gemini
    std::string text;       // testo inviato a Gemini (per le risposte AI: la risposta grezza)
    std::string shown;      // testo mostrato in chat (se vuoto: text)
};

struct AiResult {
    bool ok = false;
    bool keyProblem = false;   // chiave non valida / senza permessi
    bool cancelled = false;    // fermata dall'utente (STOP)
    int status = 0;            // ultimo codice HTTP
    std::string text;          // risposta del modello
    std::string error;         // messaggio d'errore leggibile (italiano)
    std::string model;         // modello che ha risposto
};

// Pulisce una chiave incollata (spazi, a capo, virgolette, prefisso "key=").
std::string SanitizeApiKey(const std::string& raw);

// Chat di creazione palle. Bloccante: chiamare da un thread.
AiResult GeminiGenerate(const std::string& apiKey, const std::vector<ChatTurn>& history, const std::string& curScript);

// Verifica la chiave elencando i modelli disponibili. Bloccante: chiamare da un thread.
AiResult GeminiCheckKey(const std::string& apiKey);

// Streaming: testo del modello ricevuto finora (si chiama dal thread del gioco mentre il job gira).
std::string AiStreamPartial();
void AiBeginRequest();                             // azzera STOP e testo parziale (chiamare prima di avviare il job)
void AiCancel();                                   // ferma la richiesta in corso (STOP)
// Modalita': 0 Turbo (modello lite), 1 Veloce (flash, pensiero minimo), 2 Accurata (flash, pensiero basso).
void AiSetMode(int mode); int AiGetMode();
void AiSetModel(const std::string& m); std::string AiGetModel(); void AiForgetModel();   // modello ricordato tra le sessioni

// Appunti (su Android tramite JNI; su PC usa raylib direttamente)
void NativeClipboardSet(const std::string& text); std::string NativeClipboardGet();

bool NativeOnline();                                              // il telefono ha una rete con internet? (su PC sempre true)
void NativeAiJobStarted();                                        // Android: servizio in primo piano mentre Gemini lavora
void NativeAiJobFinished(const std::string& title, const std::string& text);   // ferma il servizio; con titolo mostra la notifica se l'app e' in secondo piano
std::string NativeNetDiagnose();                                  // test DNS + HTTPS con i tempi (bloccante: chiamare da un thread)
void NativeVibrate(int ms);   // vibrazione (Android)

// Tastiera nativa Android (su Windows non fanno nulla).
void OpenNativeInputDialog(const std::string& title, const std::string& initialText);
bool PollNativeInputDialog(std::string& outText);

#endif
