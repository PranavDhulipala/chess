/**
 * @file ollama_model.cpp
 * @brief OllamaModel: the /api/chat request, starting `ollama serve` when the
 *        connection is refused, and readable errors.
 */
#include "ui/ollama_model.hpp"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QDebug>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QProcess>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>

using namespace chess::llm;

namespace {
QString env(const char* name, const QString& fallback) {
    const QString v = qEnvironmentVariable(name);
    return v.isEmpty() ? fallback : v;
}
}  // namespace

OllamaModel::OllamaModel(QObject* parent)
    : QObject(parent),
      url_(env("CHESS_OLLAMA_URL", QStringLiteral("http://localhost:11434"))),
      model_(env("CHESS_LLM_MODEL", QStringLiteral("qwen3:8b"))) {}

OllamaModel::~OllamaModel() {
    for (QNetworkReply* r : pending_) {
        r->disconnect(this);
        r->abort();
        r->deleteLater();
    }
}

void OllamaModel::chat_async(ChatRequest request, std::function<void(ChatResult)> done) {
    if (QThread::currentThread() != thread()) {  // the network lives on the UI thread
        QMetaObject::invokeMethod(this, [this, request = std::move(request), done = std::move(done)]() mutable {
            chat_async(std::move(request), std::move(done));
        }, Qt::QueuedConnection);
        return;
    }
    QJsonArray messages;
    for (const ChatMessage& m : request.messages)
        messages.append(QJsonObject{{"role", QString::fromStdString(m.role)}, {"content", QString::fromStdString(m.content)}});
    QJsonObject body{
        {"model", model_},
        {"messages", messages},
        {"stream", false},
        {"think", false},          // qwen3: answer directly, no hidden reasoning (much faster)
        {"keep_alive", "30m"},     // stay loaded between moves
        // num_predict: a cap on the answer's length, so a model stuck repeating itself stops
        // (a plan is a few hundred tokens; the planner then sends the cut answer back to be fixed).
        {"options", QJsonObject{{"temperature", request.temperature}, {"num_ctx", 8192}, {"num_predict", 1200}}},
    };
    if (!request.json_schema.empty())
        body.insert("format", QJsonDocument::fromJson(QByteArray::fromStdString(request.json_schema)).object());
    send(QJsonDocument(body).toJson(QJsonDocument::Compact), std::move(done), 8);
}

void OllamaModel::send(const QByteArray& body, std::function<void(ChatResult)> done, int tries_left) {
    QNetworkRequest req(QUrl(url_ + "/api/chat"));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setTransferTimeout(240'000);  // the first answer includes loading the model
    QNetworkReply* reply = net_.post(req, body);
    pending_.insert(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, body, done = std::move(done), tries_left]() mutable {
        pending_.erase(reply);
        reply->deleteLater();
        const QByteArray data = reply->readAll();
        if (reply->error() == QNetworkReply::ConnectionRefusedError && tries_left > 0) {
            // No server yet: start one (once), then knock again shortly.
            if (!server_started_ && !startServer()) {
                done(std::unexpected(std::string("Ollama isn't running and wasn't found. Install it from ollama.com, "
                                                 "then run: ollama pull ") + model_.toStdString()));
                return;
            }
            QTimer::singleShot(1500, this, [this, body, done = std::move(done), tries_left]() mutable {
                send(body, std::move(done), tries_left - 1);
            });
            return;
        }
        const QJsonObject json = QJsonDocument::fromJson(data).object();
        if (reply->error() != QNetworkReply::NoError) {
            QString why = json.value("error").toString();
            if (why.contains("not found"))
                why = QStringLiteral("the model %1 isn't downloaded yet: run  ollama pull %1").arg(model_);
            if (why.isEmpty() && reply->error() == QNetworkReply::OperationCanceledError)
                why = QStringLiteral("it took more than 4 minutes (is the computer on battery, or the model too big for it?)");
            if (why.isEmpty()) why = reply->errorString();
            done(std::unexpected(why.toStdString()));
            return;
        }
        const QString content = json.value("message").toObject().value("content").toString();
        if (qEnvironmentVariableIsSet("CHESS_LLM_LOG"))  // for tuning the prompts: what went out, what came back
            qInfo().noquote() << "--- to the model:\n" << QString::fromUtf8(body) << "\n--- answer:\n" << content;
        done(content.toStdString());
    });
}

bool OllamaModel::startServer() {
    QString program = qEnvironmentVariable("CHESS_OLLAMA");
    if (program.isEmpty()) program = QStandardPaths::findExecutable("ollama");
    if (program.isEmpty()) {
        const QString local = QDir::homePath() + "/.local/ollama/bin/ollama";
        if (QFileInfo(local).isExecutable()) program = local;
    }
    if (program.isEmpty()) return false;
    server_started_ = QProcess::startDetached(program, {"serve"});
    return server_started_;
}
