/**
 * @file web_stubs.cpp
 * @brief The browser build's stand-ins for the language model and voice input.
 *
 * The desktop app talks to a local Ollama server and records the microphone
 * with child processes; a browser page can do neither. These keep the Plan
 * box's code unchanged (it hides the rows that need them in the browser) and
 * answer "not here" if anything asks anyway.
 */

#include "ui/ollama_model.hpp"
#include "ui/voice_input.hpp"

OllamaModel::OllamaModel(QObject* parent) : QObject(parent) {}

OllamaModel::~OllamaModel() = default;

void OllamaModel::chat_async(chess::llm::ChatRequest, std::function<void(chess::llm::ChatResult)> done) {
    done(std::unexpected(std::string("strategies in words need the desktop app")));
}

VoiceInput::VoiceInput(QObject* parent) : QObject(parent) {}

VoiceInput::~VoiceInput() = default;

QString VoiceInput::missing() const { return tr("the desktop app"); }

bool VoiceInput::available() const { return false; }

void VoiceInput::start() {}

void VoiceInput::stop() {}
