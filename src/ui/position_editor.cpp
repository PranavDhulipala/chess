/**
 * @file position_editor.cpp
 * @brief PositionEditor: the palette, castling and FEN controls, reading a
 *        position from a screenshot, and the editor's pieces as a FEN.
 */
#include "ui/position_editor.hpp"

#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCoreApplication>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPushButton>
#include <QShortcut>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <format>
#include <utility>

#include "core/notation.hpp"
#include "ui/style.hpp"
#include "vision/recognize.hpp"

using namespace chess;
using ui::qs;

namespace {

// The palette's order: a row of white pieces, then a row of black ones; id 12 is the eraser.
constexpr PieceType palette_types[] = {PieceType::King, PieceType::Queen, PieceType::Rook,
                                       PieceType::Bishop, PieceType::Knight, PieceType::Pawn};
constexpr int eraser_id = 12;

QString errorText(const QString& text) { return QStringLiteral("<span style='color:#d32f2f'>✗ %1</span>").arg(text); }

// The picture dropped or pasted: image data, or else an image file.
QImage imageFrom(const QMimeData* mime) {
    if (mime->hasImage()) return qvariant_cast<QImage>(mime->imageData());
    for (const QUrl& url : mime->urls())
        if (url.isLocalFile()) return QImage(url.toLocalFile());
    return {};
}

}  // namespace

PositionEditor::PositionEditor(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    auto* help = new QLabel(tr("Pick a piece, then click squares to place it. Right-click a square to empty it."));
    help->setWordWrap(true);
    layout->addWidget(help);
    layout->addLayout(buildPalette());
    layout->addLayout(buildImageRow());

    auto* form = new QFormLayout;
    side_ = new QComboBox;
    side_->addItems({tr("White"), tr("Black")});
    connect(side_, &QComboBox::currentIndexChanged, this, [this] { refresh(); });
    form->addRow(tr("Side to move:"), side_);
    auto* castling = new QGridLayout;
    const char* names[] = {"White O-O", "White O-O-O", "Black O-O", "Black O-O-O"};
    for (std::size_t i = 0; i < castling_.size(); ++i) {
        castling_[i] = new QCheckBox(tr(names[i]));
        castling->addWidget(castling_[i], static_cast<int>(i / 2), static_cast<int>(i % 2));
        connect(castling_[i], &QCheckBox::toggled, this, [this] { refresh(); });
    }
    form->addRow(tr("Castling:"), castling);
    layout->addLayout(form);

    auto* setup = new QHBoxLayout;
    auto* start = new QPushButton(tr("Start position"));
    auto* clear = new QPushButton(tr("Clear board"));
    auto* flip = new QPushButton(tr("Flip board"));
    setup->addWidget(start);
    setup->addWidget(clear);
    setup->addWidget(flip);
    layout->addLayout(setup);
    connect(start, &QPushButton::clicked, this, [this] {
        const Position p = Position::start();
        for (Square s = 0; s < 64; ++s) board_[static_cast<std::size_t>(s)] = p.at(s);
        side_->setCurrentIndex(0);
        for (auto* c : castling_) c->setChecked(true);
        refresh();
    });
    connect(clear, &QPushButton::clicked, this, [this] {
        board_.fill(NoPiece);
        refresh();
    });
    connect(flip, &QPushButton::clicked, this, &PositionEditor::flipRequested);

    auto* fenRow = new QHBoxLayout;
    fen_ = new QLineEdit;
    fen_->setPlaceholderText(tr("FEN"));
    auto* load = new QPushButton(tr("Load FEN"));
    fenRow->addWidget(fen_, 1);
    fenRow->addWidget(load);
    layout->addLayout(fenRow);
    connect(load, &QPushButton::clicked, this, &PositionEditor::loadFen);

    status_ = new QLabel;
    status_->setWordWrap(true);
    status_->setTextFormat(Qt::RichText);
    layout->addWidget(status_);

    auto* playRow = new QHBoxLayout;
    me_ = new QComboBox;
    me_->addItems({tr("I play White"), tr("I play Black"), tr("I play both sides")});
    play_ = new QPushButton(tr("Play from here"));
    playRow->addWidget(me_);
    playRow->addWidget(play_, 1);
    layout->addLayout(playRow);
    connect(play_, &QPushButton::clicked, this, [this] {
        const auto p = Position::from_fen(fen());
        if (!p) return;
        const std::optional<Color> sides[] = {Color::White, Color::Black, std::nullopt};
        emit playRequested(*p, sides[me_->currentIndex()]);
    });
    layout->addStretch();
}

// Paste image, Flip pieces and what the last picture showed. Ctrl+V and drops work too.
QLayout* PositionEditor::buildImageRow() {
    auto* column = new QVBoxLayout;
    auto* row = new QHBoxLayout;
#ifdef CHESS_WEB
    auto* paste = new QPushButton(tr("Open image…"));
    paste->setToolTip(tr("Read the position from a screenshot of a 2D board"));
#else
    auto* paste = new QPushButton(tr("Paste image"));
    paste->setToolTip(tr("Read the position from a screenshot of a 2D board (Ctrl+V, or drop a picture here)"));
#endif
    auto* flip = new QPushButton(tr("Flip pieces"));
    flip->setToolTip(tr("Turn the position around, if the picture had Black at the bottom"));
    row->addWidget(paste);
    row->addWidget(flip);
    column->addLayout(row);
    imageStatus_ = new QLabel;
    imageStatus_->setWordWrap(true);
    column->addWidget(imageStatus_);
    connect(paste, &QPushButton::clicked, this, &PositionEditor::pasteClipboard);
    connect(new QShortcut(QKeySequence::Paste, this), &QShortcut::activated, this, &PositionEditor::pasteClipboard);
    connect(flip, &QPushButton::clicked, this, [this] {
        std::ranges::reverse(board_);  // square s <-> 63 - s: the board turned half a circle
        refresh();
    });
    setAcceptDrops(true);
    return column;
}

void PositionEditor::pasteClipboard() {
#ifdef CHESS_WEB
    // A web page can't read pictures from the clipboard without asking: pick a file instead.
    QFileDialog::getOpenFileContent(tr("Images (*.png *.jpg *.jpeg *.webp *.bmp)"), [this](const QString&, const QByteArray& data) {
        if (const QImage image = QImage::fromData(data); !image.isNull()) pasteImage(image);
        else if (!data.isEmpty()) imageStatus_->setText(errorText(tr("That is not a picture.")));
    }, this);
#else
    const QImage image = imageFrom(QGuiApplication::clipboard()->mimeData());
    if (image.isNull()) imageStatus_->setText(errorText(tr("The clipboard holds no picture. Copy a screenshot of a board first.")));
    else pasteImage(image);
#endif
}

void PositionEditor::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasImage() || event->mimeData()->hasUrls()) event->acceptProposedAction();
}

void PositionEditor::dropEvent(QDropEvent* event) {
    const QImage image = imageFrom(event->mimeData());
    if (image.isNull()) imageStatus_->setText(errorText(tr("That is not a picture.")));
    else pasteImage(image);
}

void PositionEditor::pasteImage(const QImage& image) {
    if (!net_) {
        const auto path = vision::find_weights(QCoreApplication::applicationDirPath().toStdU16String());
        std::expected<vision::SquareNet, std::string> net = std::unexpected(std::string(vision::WeightsFileName) + " is missing");
        if (path) net = vision::SquareNet::load_file(*path);
        if (!net) {
            imageStatus_->setText(errorText(tr("Cannot read pictures: %1").arg(qs(net.error()))));
            return;
        }
        net_ = std::move(*net);
    }
    const QImage rgb = image.convertToFormat(QImage::Format_RGB888);
    vision::Image picture(rgb.width(), rgb.height());
    for (int y = 0; y < rgb.height(); ++y) std::copy_n(rgb.constScanLine(y), rgb.width() * 3, picture.at(0, y));
    const auto seen = vision::recognize(picture, *net_);
    if (!seen) {
        imageStatus_->setText(errorText(qs(seen.error())));
        return;
    }
    board_ = seen->pieces;
    side_->setCurrentIndex(0);
    // Guess castling from the king and rook squares, and show the guess in the boxes.
    for (auto* c : castling_) c->setChecked(true);
    if (const auto guessed = Position::from_fen(fen())) setCastling(guessed->castling_rights());
    imageStatus_->setText(tr("Found the board, %1 pieces (%2 at the bottom); check the squares, then pick who moves.")
                              .arg(seen->piece_count)
                              .arg(seen->white_at_bottom ? tr("White") : tr("Black")));
    refresh();
}

// Twelve piece buttons and the eraser; exactly one is chosen.
QLayout* PositionEditor::buildPalette() {
    palette_ = new QButtonGroup(this);
    palette_->setExclusive(true);
    auto* grid = new QGridLayout;
    int id = 0;
    for (int row = 0; row < 2; ++row) {
        const Color c = row == 0 ? Color::White : Color::Black;
        for (int col = 0; col < 6; ++col) {
            auto* b = new QToolButton;
            b->setText(ui::pieceGlyph(palette_types[col], c == Color::White));  // White hollow, as on a printed diagram
            QFont f = b->font();
            f.setPointSize(22);
            b->setFont(f);
            b->setCheckable(true);
            b->setMinimumSize(44, 44);
            palette_->addButton(b, id++);
            grid->addWidget(b, row, col);
        }
    }
    auto* eraser = new QToolButton;
    eraser->setText(tr("Erase"));
    eraser->setCheckable(true);
    eraser->setMinimumHeight(44);
    palette_->addButton(eraser, eraser_id);
    grid->addWidget(eraser, 0, 6, 2, 1);
    connect(palette_, &QButtonGroup::idClicked, this, [this](int clicked) {
        if (clicked == eraser_id) tool_.reset();
        else tool_ = Piece{palette_types[clicked % 6], clicked < 6 ? Color::White : Color::Black};
    });
    palette_->button(0)->setChecked(true);
    tool_ = Piece{PieceType::King, Color::White};
    return grid;
}

void PositionEditor::load(const Position& p) {
    for (Square s = 0; s < 64; ++s) board_[static_cast<std::size_t>(s)] = p.at(s);
    side_->setCurrentIndex(p.side_to_move() == Color::White ? 0 : 1);
    setCastling(p.castling_rights());
    refresh();
}

void PositionEditor::loadFen() {
    const auto p = Position::from_fen(fen_->text().trimmed().toStdString());
    if (!p) {
        status_->setText(errorText(qs(p.error())));
        return;
    }
    load(*p);
}

void PositionEditor::setCastling(std::uint8_t rights) {
    castling_[0]->setChecked(rights & WhiteKingSide);
    castling_[1]->setChecked(rights & WhiteQueenSide);
    castling_[2]->setChecked(rights & BlackKingSide);
    castling_[3]->setChecked(rights & BlackQueenSide);
}

void PositionEditor::onBoardSquare(Square s, Qt::MouseButton button) {
    auto& cell = board_[static_cast<std::size_t>(s)];
    if (button == Qt::RightButton || !tool_) {
        cell = NoPiece;
    } else if (cell == *tool_) {
        cell = NoPiece;  // clicking the same piece again removes it
    } else {
        if (tool_->type == PieceType::King) {  // only one king per side
            for (auto& other : board_)
                if (other == *tool_) other = NoPiece;
        }
        cell = *tool_;
    }
    refresh();
}

std::string PositionEditor::fen() const {
    // Castling is only possible with the king and rook on their home squares.
    const auto at = [&](std::string_view sq) { return board_[static_cast<std::size_t>(*parse_square(sq))]; };
    const Piece WK{PieceType::King, Color::White}, WR{PieceType::Rook, Color::White};
    const Piece BK{PieceType::King, Color::Black}, BR{PieceType::Rook, Color::Black};
    std::string castling;
    if (castling_[0]->isChecked() && at("e1") == WK && at("h1") == WR) castling += 'K';
    if (castling_[1]->isChecked() && at("e1") == WK && at("a1") == WR) castling += 'Q';
    if (castling_[2]->isChecked() && at("e8") == BK && at("h8") == BR) castling += 'k';
    if (castling_[3]->isChecked() && at("e8") == BK && at("a8") == BR) castling += 'q';
    if (castling.empty()) castling = "-";
    return std::format("{} {} {} - 0 1", board_fen(board_), side_->currentIndex() == 0 ? 'w' : 'b', castling);
}

void PositionEditor::refresh() {
    const std::string text = fen();
    fen_->setText(qs(text));
    const auto p = Position::from_fen(text);
    if (!p) {
        status_->setText(errorText(qs(p.error())));
    } else if (p->legal_moves().empty()) {
        status_->setText(p->in_check() ? tr("<span style='color:#b8960b'>Legal, but it is already checkmate.</span>")
                                       : tr("<span style='color:#b8960b'>Legal, but it is already stalemate.</span>"));
    } else {
        status_->setText(tr("<span style='color:#1b8a3a'>✓ Legal position.</span>"));
    }
    play_->setEnabled(p.has_value() && !p->legal_moves().empty());
    emit boardChanged();
}
