/**
 * @file voice_input.hpp
 * @brief Speaking a strategy: records the microphone (arecord) until stop(),
 *        then turns the speech into text locally with whisper.cpp.
 *
 * Nothing leaves the machine. Linux only for now (arecord); available() says
 * if it can work. Settings, from the environment:
 *
 *   CHESS_WHISPER        whisper-cli   (default ~/.local/src/whisper.cpp/build/bin/whisper-cli)
 *   CHESS_WHISPER_MODEL  the model     (default ~/.local/src/whisper.cpp/models/ggml-base.en.bin)
 */
#pragma once

#include <QObject>
#include <QString>

class QProcess;

/**
 * @brief Push-to-talk speech to text with child processes (arecord, whisper-cli).
 * @note UI thread only; results arrive as signals.
 */
class VoiceInput final : public QObject {
    Q_OBJECT
public:
    /** @brief Finds the programs and the model; starts nothing yet. */
    explicit VoiceInput(QObject* parent = nullptr);
    /** @brief Kills a recording in progress. */
    ~VoiceInput() override;

    /** @brief Whether arecord, whisper-cli and the speech model are all there. */
    bool available() const;
    /** @brief What is missing, for a message ("arecord (to record the microphone)"); empty if available(). */
    QString missing() const;
    /** @brief Whether start() was called and stop() not yet. */
    bool recording() const { return recorder_ != nullptr; }
    /** @brief Starts recording until stop(); does nothing if already recording or not available(). Emits failed() if arecord won't start. */
    void start();
    /** @brief Stops recording, then transcribes in the background: heard() or failed() follows. */
    void stop();

signals:
    /** @brief The transcription, with whisper's noise tags ("[BLANK_AUDIO]") removed; never empty. */
    void heard(const QString& text);
    /** @brief Recording or transcription failed, or nothing was heard; `why` is a readable reason. */
    void failed(const QString& why);

private:
    QString whisper_, model_, arecord_, wav_;  // program paths, model path, the temporary recording
    QProcess* recorder_ = nullptr;
};
