/**
 * @file ollama_model.hpp
 * @brief The language model in the app: a local Ollama server over HTTP
 *        (/api/chat). Nothing leaves the machine.
 *
 * If the server isn't running, it starts one (`ollama serve`, found on PATH
 * or in ~/.local/ollama/bin) and tries again. Settings, from the environment:
 *
 *   CHESS_OLLAMA_URL    default http://localhost:11434
 *   CHESS_LLM_MODEL     default qwen3:8b
 *   CHESS_OLLAMA        the ollama program, if it's somewhere else
 *   CHESS_LLM_LOG       if set, logs every prompt and answer (for tuning prompts)
 */
#pragma once

#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <set>

#include "llm/language_model.hpp"

class QNetworkReply;

/** @brief ILanguageModel backed by a local Ollama server. */
class OllamaModel final : public QObject, public chess::llm::ILanguageModel {
    Q_OBJECT
public:
    /** @brief Reads the server URL and model name from the environment; connects on the first chat. */
    explicit OllamaModel(QObject* parent = nullptr);
    /** @brief Aborts the chats in flight; their `done` callbacks are never called. */
    ~OllamaModel() override;

    /**
     * @brief Sends a chat to the server (non-streaming, no hidden reasoning,
     *        answer capped at 1200 tokens).
     * @param request The messages, the optional JSON schema for the answer, and the temperature.
     * @param done Called once with the answer's text or a readable error, on
     *        this object's (the UI) thread; not called if this object is destroyed first.
     * @note May be called from any thread: the call hops to this object's thread.
     */
    void chat_async(chess::llm::ChatRequest request, std::function<void(chess::llm::ChatResult)> done) override;

    /** @brief The model's name, such as "qwen3:8b". */
    QString model() const { return model_; }

private:
    /**
     * @brief Posts a request; if the server refuses the connection, starts it
     *        (once) and retries every 1.5 s.
     * @param body The JSON request body.
     * @param done The caller's callback.
     * @param tries_left How many more refused connections to retry.
     */
    void send(const QByteArray& body, std::function<void(chess::llm::ChatResult)> done, int tries_left);
    /**
     * @brief Starts `ollama serve` as a detached process, which outlives the app.
     * @return False if no ollama program was found or it didn't start.
     */
    bool startServer();

    QNetworkAccessManager net_;
    QString url_;
    QString model_;
    bool server_started_ = false;
    std::set<QNetworkReply*> pending_;  // aborted without callbacks when the window goes
};
