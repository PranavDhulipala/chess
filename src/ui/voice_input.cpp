/**
 * @file voice_input.cpp
 * @brief VoiceInput: recording with arecord and transcribing with whisper-cli,
 *        both as child processes.
 */
#include "ui/voice_input.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

namespace {
QString env(const char* name, const QString& fallback) {
    const QString v = qEnvironmentVariable(name);
    return v.isEmpty() ? fallback : v;
}
}  // namespace

VoiceInput::VoiceInput(QObject* parent)
    : QObject(parent),
      whisper_(env("CHESS_WHISPER", QDir::homePath() + "/.local/src/whisper.cpp/build/bin/whisper-cli")),
      model_(env("CHESS_WHISPER_MODEL", QDir::homePath() + "/.local/src/whisper.cpp/models/ggml-base.en.bin")),
      arecord_(QStandardPaths::findExecutable("arecord")),
      wav_(QDir::tempPath() + "/chess-voice.wav") {}

VoiceInput::~VoiceInput() {
    if (recorder_) {
        recorder_->kill();
        recorder_->waitForFinished(1000);
    }
}

QString VoiceInput::missing() const {
    if (arecord_.isEmpty()) return tr("arecord (to record the microphone)");
    if (!QFileInfo(whisper_).isExecutable()) return tr("whisper.cpp's whisper-cli at %1").arg(whisper_);
    if (!QFileInfo::exists(model_)) return tr("the speech model at %1").arg(model_);
    return {};
}

bool VoiceInput::available() const { return missing().isEmpty(); }

void VoiceInput::start() {
    if (recorder_ || !available()) return;
    QFile::remove(wav_);
    recorder_ = new QProcess(this);
    recorder_->start(arecord_, {"-q", "-f", "S16_LE", "-r", "16000", "-c", "1", wav_});
    if (!recorder_->waitForStarted(2000)) {
        recorder_->deleteLater();
        recorder_ = nullptr;
        emit failed(tr("couldn't start recording"));
    }
}

void VoiceInput::stop() {
    if (!recorder_) return;
    QProcess* rec = std::exchange(recorder_, nullptr);
    rec->terminate();  // SIGTERM: arecord finishes the WAV file properly
    rec->waitForFinished(2000);
    rec->deleteLater();
    auto* whisper = new QProcess(this);
    connect(whisper, &QProcess::finished, this, [this, whisper](int code, QProcess::ExitStatus) {
        whisper->deleteLater();
        QString text = QString::fromUtf8(whisper->readAllStandardOutput()).simplified();
        text.remove(QRegularExpression(R"(\[[^\]]*\]|\([^)]*\))"));  // [BLANK_AUDIO], (wind blowing)...
        text = text.simplified();
        if (code != 0) emit failed(tr("speech recognition failed: %1").arg(QString::fromUtf8(whisper->readAllStandardError()).right(200)));
        else if (text.isEmpty()) emit failed(tr("I didn't catch anything: hold the button a little longer and speak up"));
        else emit heard(text);
    });
    whisper->start(whisper_, {"-m", model_, "-f", wav_, "-nt", "-np", "-l", "en", "-t", "8"});
}
