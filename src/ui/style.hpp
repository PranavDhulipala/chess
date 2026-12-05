#pragma once
// Small shared helpers for the widgets: string conversion, grade colors and
// board color themes.

#include <QColor>
#include <QString>

#include <string_view>

#include "app/coach.hpp"
#include "core/types.hpp"

namespace ui {

inline QString qs(std::string_view s) { return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size())); }

// Solid chess glyphs (the board draws white pieces filled white with an outline).
inline QString pieceGlyph(chess::PieceType t) {
    switch (t) {
        case chess::PieceType::King: return QStringLiteral("♚");
        case chess::PieceType::Queen: return QStringLiteral("♛");
        case chess::PieceType::Rook: return QStringLiteral("♜");
        case chess::PieceType::Bishop: return QStringLiteral("♝");
        case chess::PieceType::Knight: return QStringLiteral("♞");
        case chess::PieceType::Pawn: return QStringLiteral("♟");
        case chess::PieceType::None: break;
    }
    return {};
}

inline QString gradeColor(chess::Grade g) {
    switch (g) {
        case chess::Grade::Best: return "#1b8a3a";
        case chess::Grade::Good: return "#4f9a2f";
        case chess::Grade::Inaccuracy: return "#b8960b";
        case chess::Grade::Mistake: return "#e0782a";
        case chess::Grade::Blunder: return "#d32f2f";
    }
    return "#000";
}

struct BoardTheme {
    QColor light, dark;
};

// The names match chess::board_themes().
inline BoardTheme boardTheme(const QString& name) {
    if (name == "Blue") return {QColor(222, 227, 230), QColor(140, 162, 173)};
    if (name == "Green") return {QColor(238, 238, 210), QColor(118, 150, 86)};
    return {QColor(240, 217, 181), QColor(181, 136, 99)};  // Brown
}

}  // namespace ui
