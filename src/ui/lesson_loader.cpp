#include "ui/lesson_loader.hpp"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "core/position.hpp"

std::expected<std::vector<chess::Lesson>, std::string> loadLessons(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return std::unexpected("cannot open " + path.toStdString());
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &err);
    if (err.error != QJsonParseError::NoError) return std::unexpected("lessons.json: " + err.errorString().toStdString());
    if (!doc.isArray()) return std::unexpected("lessons.json: expected an array");

    std::vector<chess::Lesson> lessons;
    for (const QJsonValue& v : doc.array()) {
        const QJsonObject o = v.toObject();
        chess::Lesson l;
        l.category = o["category"].toString().toStdString();
        l.name = o["name"].toString().toStdString();
        l.fen = o["fen"].toString().toStdString();
        l.learner = o["learner"].toString() == "black" ? chess::Color::Black : chess::Color::White;
        for (const QJsonValue& m : o["line"].toArray()) l.line.push_back(m.toString().toStdString());
        l.goal_mate = o["goal"].toString() == "mate";
        l.text = o["text"].toString().toStdString();
        l.done = o["done"].toString().toStdString();
        if (auto p = chess::Position::from_fen(l.fen); !p) return std::unexpected("lesson '" + l.name + "': " + p.error());
        if (!l.goal_mate && l.line.empty()) return std::unexpected("lesson '" + l.name + "' has no moves and no goal");
        lessons.push_back(std::move(l));
    }
    return lessons;
}
