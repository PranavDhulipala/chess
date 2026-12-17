/**
 * @file online_dialog.cpp
 * @brief OnlineDialog: invite a friend or join one.
 */

#include "ui/online_dialog.hpp"

#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QVBoxLayout>

#include "app/new_game.hpp"
#include "ui/style.hpp"

using namespace chess;
using ui::qs;

OnlineDialog::OnlineDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("Play a friend"));
    auto* layout = new QVBoxLayout(this);
    // Wrapped, so the dialog fits a phone's width instead of the sentence's.
    auto* intro = new QLabel(tr("Play someone live over the internet. No coach, hints or take-backs for either of you."));
    intro->setWordWrap(true);
    layout->addWidget(intro);

    // Invite: pick the game, get a link to send.
    auto* invite = new QGroupBox(tr("Invite a friend"));
    auto* form = new QFormLayout(invite);
    colour_ = new QComboBox;
    colour_->addItems({tr("White"), tr("Black"), tr("Random")});
    time_ = new QComboBox;
    time_->addItem(tr("Untimed"), -1);
    const auto presets = time_control_presets();
    for (std::size_t i = 0; i < presets.size(); ++i)
        time_->addItem(QStringLiteral("%1 %2").arg(qs(to_string(classify(presets[i].tc))), qs(presets[i].label)), static_cast<int>(i));
    form->addRow(tr("You play:"), colour_);
    form->addRow(tr("Time:"), time_);
    auto* create = new QPushButton(tr("Create invite"));
    form->addRow(create);
    link_out_ = new QLineEdit;
    link_out_->setReadOnly(true);
    link_out_->setPlaceholderText(tr("The link to send appears here"));
    copy_ = new QPushButton(tr("Copy"));
    copy_->setEnabled(false);
    auto* out_row = new QHBoxLayout;
    out_row->addWidget(link_out_, 1);
    out_row->addWidget(copy_);
    form->addRow(out_row);
    layout->addWidget(invite);

    // Join: paste the link a friend sent.
    auto* join = new QGroupBox(tr("Join a friend"));
    auto* join_row = new QHBoxLayout(join);
    link_in_ = new QLineEdit;
    link_in_->setPlaceholderText(tr("Paste the invite link"));
    auto* join_button = new QPushButton(tr("Join"));
    join_row->addWidget(link_in_, 1);
    join_row->addWidget(join_button);
    layout->addWidget(join);
    error_ = new QLabel;
    error_->setWordWrap(true);
    error_->setStyleSheet("color: #d32f2f");
    layout->addWidget(error_);

    auto* close = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(close, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(close);

    connect(create, &QPushButton::clicked, this, [this] {
        online::GameSetup setup;
        const int c = colour_->currentIndex();
        setup.host_color = c == 0 ? Color::White : c == 1 ? Color::Black
                                                          : (QRandomGenerator::global()->bounded(2) ? Color::White : Color::Black);
        if (const int t = time_->currentData().toInt(); t >= 0)
            setup.time_control = time_control_presets()[static_cast<std::size_t>(t)].tc;
        emit hostRequested(setup);
    });
    connect(copy_, &QPushButton::clicked, this, [this] { QGuiApplication::clipboard()->setText(link_out_->text()); });
    connect(join_button, &QPushButton::clicked, this, [this] {
        if (const auto invite = online::parse_invite(link_in_->text().toStdString())) {
            emit joinRequested(*invite);
            accept();
        } else {
            error_->setText(tr("That isn't an invite link: it should end in #join=…"));
        }
    });
}

void OnlineDialog::showInvite(const QString& link) {
    link_out_->setText(link);
    link_out_->selectAll();
    copy_->setEnabled(true);
    error_->setText(ui::gray(tr("Send the link to your friend. The game starts on your board now; your clock starts when they join.")));
    error_->setStyleSheet(QString());
}
