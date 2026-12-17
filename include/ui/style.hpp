/**
 * @file style.hpp
 * @brief Small shared helpers for the widgets: string conversion, side
 *        names, grade colours and board colour themes.
 */
#pragma once

#include <QColor>
#include <QObject>
#include <QString>

#include <string_view>

#include "app/coach.hpp"
#include "core/types.hpp"

namespace ui {

/**
 * @brief Converts UTF-8 text to a QString.
 * @param s The text; it need not be null-terminated.
 * @return The text as a QString.
 */
inline QString qs(std::string_view s) { return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size())); }

/**
 * @brief The chess glyph of a piece type. The board draws the solid one for
 *        both colours (white pieces filled white with an outline).
 * @param t The piece type.
 * @param hollow The outline glyph (♔) instead of the solid one (♚), as a
 *        printed diagram shows White.
 * @return The glyph, or an empty string for PieceType::None.
 */
inline QString pieceGlyph(chess::PieceType t, bool hollow = false) {
    if (t == chess::PieceType::None) return {};
    // Unicode has them King..Pawn from U+2654 (hollow) and U+265A (solid);
    // PieceType runs Pawn (1)..King (6).
    return QString(QChar(static_cast<char16_t>((hollow ? 0x2654 : 0x265A) + 6 - static_cast<int>(t))));
}

/**
 * @brief Gray text, for hints and side remarks.
 * @param html The text (HTML).
 * @return It in a gray span.
 */
inline QString gray(const QString& html) { return QStringLiteral("<span style='color:gray'>%1</span>").arg(html); }

/** @brief "White" or "Black", translated. */
inline QString colorName(chess::Color c) { return c == chess::Color::White ? QObject::tr("White") : QObject::tr("Black"); }

/**
 * @brief The colour a grade is shown in, from teal (brilliant) to red (blunder).
 * @param g The grade.
 * @return A CSS colour ("#rrggbb"), usable in rich text and with QColor.
 */
inline QString gradeColor(chess::Grade g) {
    switch (g) {
        case chess::Grade::Brilliant: return "#1aa3a0";
        case chess::Grade::Great: return "#3b7fc4";
        case chess::Grade::Best: return "#1b8a3a";
        case chess::Grade::Excellent: return "#3a9a44";
        case chess::Grade::Good: return "#4f9a2f";
        case chess::Grade::Inaccuracy: return "#b8960b";
        case chess::Grade::Mistake: return "#e0782a";
        case chess::Grade::Blunder: return "#d32f2f";
    }
    return "#000";
}

/**
 * @brief A grade as rich text, bold in its colour.
 * @param g The grade.
 * @param prefix Text between the symbol and the name, such as "Nf3: ".
 * @return "? Mistake", or with a prefix "? Nf3: Mistake".
 */
inline QString gradeTag(chess::Grade g, const QString& prefix = {}) {
    return QStringLiteral("<span style='color:%1;font-weight:bold'>%2 %3%4</span>")
        .arg(gradeColor(g), qs(chess::grade_symbol(g)), prefix, qs(chess::grade_name(g)));
}

/** @brief The colours of the light and dark squares. */
struct BoardTheme {
    QColor light, dark;
};

/**
 * @brief A board theme by name.
 * @param name "Brown", "Blue" or "Green", the names of chess::board_themes().
 * @return The theme; Brown for any other name.
 */
inline BoardTheme boardTheme(const QString& name) {
    if (name == "Blue") return {QColor(222, 227, 230), QColor(140, 162, 173)};
    if (name == "Green") return {QColor(238, 238, 210), QColor(118, 150, 86)};
    return {QColor(240, 217, 181), QColor(181, 136, 99)};  // Brown
}

}  // namespace ui
