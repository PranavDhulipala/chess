/**
 * @file new_game_dialog.cpp
 * @brief NewGameDialog: the controls, and the summary of what Start will do.
 */
#include "ui/new_game_dialog.hpp"

#include <QButtonGroup>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <cmath>

#include "app/levels.hpp"
#include "ui/style.hpp"

using namespace chess;
using ui::qs;

namespace {

constexpr int Untimed = -1;
constexpr int CustomTime = -2;

}  // namespace

NewGameDialog::NewGameDialog(NewGameOptions options, bool stockfish_available, QWidget* parent)
    : QDialog(parent), options_(std::move(options)), stockfish_available_(stockfish_available) {
    setWindowTitle(tr("New game"));
    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout;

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
        time_->addItem(QStringLiteral("%1 %2").arg(qs(to_string(classify(presets[i].tc))), qs(presets[i].label)), static_cast<int>(i));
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
#ifndef CHESS_WEB  // a browser can't run Stockfish
    engine_->addItem(stockfish_available_ ? tr("Stockfish") : tr("Stockfish (not found)"), static_cast<int>(EngineKind::Stockfish));
#endif
    engine_->addItem(tr("Chess engine"), static_cast<int>(EngineKind::Own));
    engine_->setCurrentIndex(std::max(0, engine_->findData(static_cast<int>(options_.engine))));
    level_ = new QComboBox;
    for (const auto& l : levels()) level_->addItem(qs(l.name));
    level_->setCurrentIndex(std::clamp(options_.level, 1, static_cast<int>(levels().size())) - 1);
    engine_note_ = new QLabel;
    engine_note_->setWordWrap(true);
    engine_note_->setStyleSheet("color: #b8600b");
    form->addRow(tr("Opponent:"), engine_);
    form->addRow(QString(), engine_note_);
    form->addRow(tr("Strength:"), level_);
#ifdef CHESS_WEB  // our engine is the only opponent: nothing to choose
    form->setRowVisible(engine_, false);
    form->setRowVisible(engine_note_, false);
#endif
    layout->addLayout(form);

    summary_ = new QLabel;
    summary_->setWordWrap(true);
    summary_->setTextFormat(Qt::RichText);
    layout->addWidget(summary_);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    buttons->addButton(tr("Start"), QDialogButtonBox::AcceptRole)->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    const auto changed = [this] {
        if (updating_) return;
        readControls();
        refresh();
    };
    connect(side_, &QButtonGroup::idClicked, this, changed);
    connect(time_, &QComboBox::currentIndexChanged, this, changed);
    connect(minutes_, &QDoubleSpinBox::valueChanged, this, changed);
    connect(increment_, &QSpinBox::valueChanged, this, changed);
    connect(engine_, &QComboBox::currentIndexChanged, this, changed);
    connect(level_, &QComboBox::currentIndexChanged, this, changed);
    readControls();
    refresh();
}

void NewGameDialog::readControls() {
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
}

void NewGameDialog::refresh() {
    updating_ = true;
    custom_time_->setVisible(time_->currentData().toInt() == CustomTime);
    speed_->setText(options_.time ? qs(to_string(classify(*options_.time))) : QString());

    const EngineChoice choice = choose_engine(options_.engine, stockfish_available_);
    engine_note_->setText(qs(choice.note));
    engine_note_->setVisible(!choice.note.empty());

    // What Start will do.
    std::mt19937 preview(0);
    const GameSetup setup = plan_game(options_, stockfish_available_, preview);
    std::string description = setup.description;
    if (const auto cut = description.find(", you got"); cut != std::string::npos) description.resize(cut);  // decided at Start
    QString text = tr("<b>%1</b>").arg(qs(description));
    text += tr("<br>Opponent: %1.").arg(qs(engine_name(setup.engine)));
    if (options_.side == Side::Black) text += tr(" It moves first.");
    summary_->setText(text);
    updating_ = false;
}
