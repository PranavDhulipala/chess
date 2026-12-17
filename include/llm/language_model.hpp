/**
 * @file language_model.hpp
 * @brief A language model as the app sees it: send a chat, get text back.
 *
 * The app's model is a local one (Ollama, ui/ollama_model.*); tests use a
 * fake that answers from a script. Everything in src/llm knows only this
 * interface.
 */
#pragma once

#include <expected>
#include <functional>
#include <string>
#include <vector>

namespace chess::llm {

/** @brief One message of a chat. */
struct ChatMessage {
    std::string role;     // "system", "user" or "assistant"
    std::string content;
};

/** @brief A chat to send to the model, and how it should answer. */
struct ChatRequest {
    std::vector<ChatMessage> messages;
    std::string json_schema;   // the answer must be JSON of this schema ("" = free text)
    double temperature = 0.2;
};

/** @brief The model's answer, or a description of what went wrong. */
using ChatResult = std::expected<std::string, std::string>;

/** @brief Something that answers chats asynchronously. */
class ILanguageModel {
public:
    virtual ~ILanguageModel() = default;
    /**
     * @brief Sends a chat and reports the answer later.
     * @param request The messages, schema and temperature.
     * @param done Called exactly once with the answer or an error, on any thread.
     */
    virtual void chat_async(ChatRequest request, std::function<void(ChatResult)> done) = 0;
};

}  // namespace chess::llm
