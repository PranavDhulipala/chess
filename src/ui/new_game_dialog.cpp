#include "ui/new_game_dialog.hpp"

#include <QButtonGroup>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGraphicsOpacityEffect>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <cmath>

#include "app/levels.hpp"
#include "ui/board_widget.hpp"
#include "ui/style.hpp"

using namespace chess;
using ui::qs;

namespace {

constexpr int Untimed = -1;
constexpr int CustomTime = -2;
constexpr int CustomHandicap = 100;

QString variantInfo(Variant v) {
    switch (v) {
        case Variant::Standard: return QObject::tr("The normal rules.");
        case Variant::Chess960: return QObject::tr("The back rank is shuffled (960 ways); castling still works.");
        case Variant::KingOfTheHill: return QObject::tr("Bring your king to one of the four centre squares to win.");
        case Variant::ThreeCheck: return QObject::tr("Give check three times to win.");
        case Variant::Atomic: return QObject::tr("Captures explode and take the pieces around them along. Blow up the enemy king.");
        case Variant::Crazyhouse: return QObject::tr("Captured pieces join your side: drop them back in instead of moving.");
    }
    return {};
}

}  // namespace

NewGameDialog::NewGameDialog(NewGameOptions options, bool stockfish_available, QWidget* parent)
    : QDialog(parent), options_(std::move(options)), stockfish_available_(stockfish_available) {
    setWindowTitle(tr("New game"));
    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout;

    // Variant.
    variant_ = new QComboBox;
    for (const Variant v : AllVariants) variant_->addItem(qs(variant_name(v)), static_cast<int>(v));
    variant_->setCurrentIndex(variant_->findData(static_cast<int>(options_.variant)));
    form->addRow(tr("Variant:"), variant_);
    variant_info_ = new QLabel;
    variant_info_->setWordWrap(true);
    variant_info_->setStyleSheet("color: gray");
    form->addRow(QString(), variant_info_);
    chess960_ = new QSpinBox;
    chess960_->setRange(-1, 959);
    chess960_->setSpecialValueText(tr("Random"));
    chess960_->setValue(options_.chess960_position);
    chess960_->setToolTip(tr("Start position number 0 to 959 (518 is the normal setup), or Random"));
    chess960_label_ = new QLabel(tr("Position:"));
    form->addRow(chess960_label_, chess960_);

    // Side.
    side_ = new QButtonGroup(this);
    auto* sides = new QHBoxLayout;
    const QString names[] = {tr("White"), tr("Black"), tr("Random")};
    for (int i = 0; i < 3; ++i) {
        auto* b = new QRadioButton(names[i]);
        side_->addButton(b, i);
        sides->addWidget(b);
    }
    side_->button(static_cast<int>(options_.side))->setChecked(true);
    sides->addStretch();
    form->addRow(tr("You play:"), sides);

    // Time control.
    time_ = new QComboBox;
    time_->addItem(tr("Untimed"), Untimed);
    const auto presets = time_control_presets();
    for (std::size_t i = 0; i < presets.size(); ++i)
        time_->addItem(QStringLiteral("%1 %2").arg(qs(to_string(presets[i].speed())), qs(presets[i].label)), static_cast<int>(i));
    time_->addItem(tr("Custom…"), CustomTime);
    int time_index = 0;
    if (options_.time) {
        time_index = time_->count() - 1;
        for (std::size_t i = 0; i < presets.size(); ++i)
            if (presets[i].tc == *options_.time) time_index = static_cast<int>(i) + 1;
    }
    time_->setCurrentIndex(time_index);
    minutes_ = new QDoubleSpinBox;
    minutes_->setRange(0.5, 180);
    minutes_->setSingleStep(1);
    minutes_->setDecimals(1);
    minutes_->setSuffix(tr(" min"));
    minutes_->setValue(options_.time ? static_cast<double>(options_.time->base.count()) / 60'000.0 : 10);
    increment_ = new QSpinBox;
    increment_->setRange(0, 60);
    increment_->setPrefix(tr("+ "));
    increment_->setSuffix(tr(" s per move"));
    increment_->setValue(options_.time ? static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(options_.time->increment).count()) : 5);
    custom_time_ = new QWidget;
    auto* custom = new QHBoxLayout(custom_time_);
    custom->setContentsMargins(0, 0, 0, 0);
    custom->addWidget(minutes_);
    custom->addWidget(increment_);
    speed_ = new QLabel;
    speed_->setStyleSheet("color: gray");
    custom->addWidget(speed_, 1);
    form->addRow(tr("Time control:"), time_);
    form->addRow(QString(), custom_time_);

    // Opponent.
    engine_ = new QComboBox;
    engine_->addItem(stockfish_available_ ? tr("Stockfish") : tr("Stockfish (not found)"), static_cast<int>(EngineKind::Stockfish));
    engine_->addItem(tr("ChessCpp engine (ours)"), static_cast<int>(EngineKind::Own));
    engine_->setCurrentIndex(options_.engine == EngineKind::Own ? 1 : 0);
    level_ = new QComboBox;
    for (const auto& l : levels()) level_->addItem(qs(l.name));
    level_->setCurrentIndex(std::clamp(options_.level, 1, static_cast<int>(levels().size())) - 1);
    engine_note_ = new QLabel;
    engine_note_->setWordWrap(true);
    engine_note_->setStyleSheet("color: #b8600b");
    form->addRow(tr("Opponent:"), engine_);
    form->addRow(QString(), engine_note_);
    form->addRow(tr("Strength:"), level_);
    layout->addLayout(form);

    // Handicap.
    handicap_box_ = new QGroupBox(tr("Handicap (the computer gives odds; standard chess only)"));
    auto* hl = new QHBoxLayout(handicap_box_);
    handicap_board_ = new BoardWidget;
    handicap_board_->setMinimumSize(200, 200);
    handicap_board_->setMaximumSize(240, 240);
    handicap_board_->setEditMode(true);
    hl->addWidget(handicap_board_);
    auto* hr = new QVBoxLayout;
    handicap_ = new QComboBox;
    handicap_->addItem(qs(handicap_name(Handicap::None)), static_cast<int>(Handicap::None));
    for (const Handicap h : {Handicap::PawnAndMove, Handicap::Knight, Handicap::Rook, Handicap::Queen, Handicap::TwoPieces})
        handicap_->addItem(qs(handicap_name(h)), static_cast<int>(h));
    handicap_->addItem(tr("Custom (click pieces)"), CustomHandicap);
    hr->addWidget(handicap_);
    auto* help = new QLabel(tr("Or click the computer's pieces on the board to take them off (click again to put one back)."));
    help->setWordWrap(true);
    help->setStyleSheet("color: gray");
    hr->addWidget(help);
    handicap_info_ = new QLabel;
    handicap_info_->setWordWrap(true);
    handicap_info_->setTextFormat(Qt::RichText);
    hr->addWidget(handicap_info_);
    hr->addStretch();
    hl->addLayout(hr, 1);
    layout->addWidget(handicap_box_);

    draft_ = options_.handicap_draft(giver());

    summary_ = new QLabel;
    summary_->setWordWrap(true);
    summary_->setTextFormat(Qt::RichText);
    layout->addWidget(summary_);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    start_ = buttons->addButton(tr("Start"), QDialogButtonBox::AcceptRole);
    start_->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    const auto changed = [this] {
        if (updating_) return;
        readControls();
        refresh();
    };
    connect(variant_, &QComboBox::currentIndexChanged, this, changed);
    connect(chess960_, &QSpinBox::valueChanged, this, changed);
    connect(side_, &QButtonGroup::idClicked, this, changed);
    connect(time_, &QComboBox::currentIndexChanged, this, changed);
    connect(minutes_, &QDoubleSpinBox::valueChanged, this, changed);
    connect(increment_, &QSpinBox::valueChanged, this, changed);
    connect(engine_, &QComboBox::currentIndexChanged, this, changed);
    connect(level_, &QComboBox::currentIndexChanged, this, changed);
    connect(handicap_, &QComboBox::currentIndexChanged, this, [this, changed] {
        if (updating_) return;
        const int h = handicap_->currentData().toInt();
        if (h != CustomHandicap) draft_.set_preset(static_cast<Handicap>(h));
        changed();
    });
    connect(handicap_board_, &BoardWidget::squareClicked, this, [this, changed](Square s, Qt::MouseButton) {
        if (!handicap_box_->isEnabled()) return;
        if (draft_.toggle(s)) changed();
    });

    readControls();
    refresh();
}

Color NewGameDialog::giver() const {
    // The computer gives the odds; for Random, show it as Black (the board turns round if needed).
    return options_.side == Side::Black ? Color::White : Color::Black;
}

void NewGameDialog::readControls() {
    options_.variant = static_cast<Variant>(variant_->currentData().toInt());
    options_.chess960_position = chess960_->value();
    options_.side = static_cast<Side>(std::max(0, side_->checkedId()));
    const int t = time_->currentData().toInt();
    if (t == Untimed) {
        options_.time.reset();
    } else if (t == CustomTime) {
        options_.time = TimeControl{Millis(std::llround(minutes_->value() * 60'000)), Millis(increment_->value() * 1000LL)};
    } else {
        options_.time = time_control_presets()[static_cast<std::size_t>(t)].tc;
    }
    options_.engine = static_cast<EngineKind>(engine_->currentData().toInt());
    options_.level = level_->currentIndex() + 1;
    draft_.set_giver(giver());
    // The handicap only counts in standard chess.
    const bool standard = options_.variant == Variant::Standard;
    options_.handicap = standard && !draft_.custom() ? draft_.preset() : Handicap::None;
    options_.handicap_squares = standard && draft_.custom() ? draft_.removed_white() : std::vector<Square>{};
}

void NewGameDialog::refresh() {
    updating_ = true;
    const bool is960 = options_.variant == Variant::Chess960;
    chess960_->setVisible(is960);
    chess960_label_->setVisible(is960);
    variant_info_->setText(variantInfo(options_.variant));
    custom_time_->setVisible(time_->currentData().toInt() == CustomTime);
    speed_->setText(options_.time ? qs(to_string(classify(*options_.time))) : QString());

    const EngineChoice choice = choose_engine(options_.variant, options_.engine, stockfish_available_);
    engine_note_->setText(qs(choice.note));
    engine_note_->setVisible(!choice.note.empty());

    // The handicap editor.
    const bool standard = options_.variant == Variant::Standard;
    handicap_box_->setEnabled(standard);
    // The board paints itself: fade it out when the editor is off.
    if (!handicap_board_->graphicsEffect()) handicap_board_->setGraphicsEffect(new QGraphicsOpacityEffect(handicap_board_));
    static_cast<QGraphicsOpacityEffect*>(handicap_board_->graphicsEffect())->setOpacity(standard ? 1.0 : 0.35);
    const int item = draft_.custom() ? handicap_->count() - 1 : handicap_->findData(static_cast<int>(draft_.preset()));
    handicap_->setCurrentIndex(std::max(0, item));
    handicap_board_->setFlipped(giver() == Color::White);  // the learner at the bottom
    handicap_board_->setPieces(draft_.board());
    handicap_board_->setHints(draft_.removed());
    if (!standard) {
        handicap_info_->setText(tr("<span style='color:gray'>Not in %1.</span>").arg(qs(variant_name(options_.variant))));
    } else if (const auto pos = draft_.build(); !pos) {
        handicap_info_->setText(QStringLiteral("<span style='color:#d32f2f'>✗ %1</span>").arg(qs(pos.error())));
    } else {
        handicap_info_->setText(tr("<span style='color:#1b8a3a'>✓ %1</span>").arg(qs(draft_.describe())));
    }

    // What Start will do.
    std::mt19937 preview(0);
    const auto setup = plan_game(options_, stockfish_available_, preview);
    if (setup) {
        std::string description = setup->description;
        if (const auto cut = description.find(" (you got"); cut != std::string::npos) description.resize(cut);  // decided at Start
        QString text = tr("<b>%1</b>").arg(qs(description));
        text += tr("<br>Opponent: %1.").arg(qs(engine_name(setup->engine)));
        if (options_.side != Side::Random && setup->start.side_to_move() != setup->me) text += tr(" It moves first.");
        summary_->setText(text);
    } else {
        summary_->setText(QStringLiteral("<span style='color:#d32f2f'>✗ %1</span>").arg(qs(setup.error())));
    }
    start_->setEnabled(setup.has_value());
    updating_ = false;
}
