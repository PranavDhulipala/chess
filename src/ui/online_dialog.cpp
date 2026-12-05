#include "ui/online_dialog.hpp"

#include <QCheckBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include "ui/style.hpp"

using namespace chess;
using ui::qs;

OnlineDialog::OnlineDialog(OnlineGameController& online, AppSettings& settings, QWidget* parent)
    : QDialog(parent), online_(online), settings_(settings) {
    setWindowTitle(tr("Play online"));
    auto* layout = new QVBoxLayout(this);

    auto* serverBox = new QGroupBox(tr("Server"));
    auto* serverForm = new QFormLayout(serverBox);
    host_ = new QLineEdit(qs(settings_.online_host));
    port_ = new QLineEdit(qs(settings_.online_port));
    port_->setMaximumWidth(80);
    auto* hostRow = new QHBoxLayout;
    hostRow->addWidget(host_, 1);
    hostRow->addWidget(new QLabel(tr("Port:")));
    hostRow->addWidget(port_);
    serverForm->addRow(tr("Host:"), hostRow);
    tls_ = new QCheckBox(tr("Use TLS (chess_server --tls-port, usually 7879)"));
    tls_->setChecked(settings_.online_tls);
    serverForm->addRow(tls_);
    ca_ = new QLineEdit(qs(settings_.online_ca));
    ca_->setPlaceholderText(tr("CA certificate (PEM); empty: the system's trusted CAs"));
    ca_browse_ = new QPushButton(tr("Browse…"));
    auto* caRow = new QHBoxLayout;
    caRow->addWidget(ca_, 1);
    caRow->addWidget(ca_browse_);
    serverForm->addRow(tr("CA file:"), caRow);
    layout->addWidget(serverBox);

    auto* accountBox = new QGroupBox(tr("Account"));
    auto* accountForm = new QFormLayout(accountBox);
    user_ = new QLineEdit(qs(settings_.online_user));
    password_ = new QLineEdit;
    password_->setEchoMode(QLineEdit::Password);
    password_->setToolTip(tr("Sent to the server only (use TLS on a network); never stored."));
    create_ = new QCheckBox(tr("Create the account if it doesn't exist"));
    connect_ = new QPushButton(tr("Connect"));
    accountForm->addRow(tr("User:"), user_);
    accountForm->addRow(tr("Password:"), password_);
    accountForm->addRow(create_);
    accountForm->addRow(connect_);
    layout->addWidget(accountBox);

    auto* gameBox = new QGroupBox(tr("Find a game"));
    auto* gameLayout = new QVBoxLayout(gameBox);
    auto* challengeRow = new QHBoxLayout;
    opponent_ = new QLineEdit;
    opponent_->setPlaceholderText(tr("opponent's user name"));
    challenge_ = new QPushButton(tr("Challenge"));
    matchmaking_ = new QPushButton(tr("Any opponent"));
    matchmaking_->setToolTip(tr("Matchmaking: play the next player who also asks for any opponent"));
    challengeRow->addWidget(opponent_, 1);
    challengeRow->addWidget(challenge_);
    challengeRow->addWidget(matchmaking_);
    gameLayout->addLayout(challengeRow);
    gameLayout->addWidget(new QLabel(tr("Challenges for you:")));
    challenges_ = new QListWidget;
    challenges_->setMaximumHeight(70);
    accept_ = new QPushButton(tr("Accept"));
    auto* acceptRow = new QHBoxLayout;
    acceptRow->addWidget(challenges_, 1);
    acceptRow->addWidget(accept_, 0, Qt::AlignTop);
    gameLayout->addLayout(acceptRow);
    layout->addWidget(gameBox);

    state_ = new QLabel;
    QFont f = state_->font();
    f.setBold(true);
    state_->setFont(f);
    layout->addWidget(state_);
    log_ = new QPlainTextEdit;
    log_->setReadOnly(true);
    log_->setMaximumBlockCount(200);
    log_->setMinimumHeight(90);
    layout->addWidget(log_, 1);

    connect(ca_browse_, &QPushButton::clicked, this, [this] {
        const QString file = QFileDialog::getOpenFileName(this, tr("CA certificate"), ca_->text(), tr("PEM files (*.pem *.crt);;All files (*)"));
        if (!file.isEmpty()) ca_->setText(file);
    });
    connect(tls_, &QCheckBox::toggled, this, [this] { refresh(); });
    connect(connect_, &QPushButton::clicked, this, &OnlineDialog::onConnect);
    connect(challenge_, &QPushButton::clicked, this, [this] {
        if (!opponent_->text().trimmed().isEmpty()) online_.seek(opponent_->text().trimmed().toStdString());
    });
    connect(opponent_, &QLineEdit::returnPressed, challenge_, &QPushButton::click);
    connect(matchmaking_, &QPushButton::clicked, this, [this] { online_.seek(); });
    connect(accept_, &QPushButton::clicked, this, [this] {
        if (auto* item = challenges_->currentItem() ? challenges_->currentItem() : challenges_->item(0))
            online_.seek(item->text().toStdString());
    });
    connect(challenges_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) { online_.seek(item->text().toStdString()); });

    online_.add_listener(this);
    resize(460, 560);
    refresh();
}

OnlineDialog::~OnlineDialog() { online_.remove_listener(this); }

void OnlineDialog::connectAs(const QString& host, const QString& port, const QString& user, const QString& password, bool create) {
    host_->setText(host);
    port_->setText(port);
    user_->setText(user);
    password_->setText(password);
    create_->setChecked(create);
    onConnect();
}

void OnlineDialog::challenge(const QString& opponent) {
    opponent_->setText(opponent);
    if (opponent.isEmpty()) online_.seek();
    else online_.seek(opponent.toStdString());
}

void OnlineDialog::onConnect() {
    if (online_.state() != OnlineState::Offline) {
        online_.disconnect();
        return;
    }
    if (user_->text().trimmed().isEmpty()) {
        log_->appendPlainText(tr("Enter a user name."));
        return;
    }
    settings_.online_host = host_->text().trimmed().toStdString();
    settings_.online_port = port_->text().trimmed().toStdString();
    settings_.online_tls = tls_->isChecked();
    settings_.online_ca = ca_->text().trimmed().toStdString();
    settings_.online_user = user_->text().trimmed().toStdString();
    emit settingsChanged();

    OnlineSettings s;
    s.host = settings_.online_host;
    s.port = settings_.online_port;
    s.tls = settings_.online_tls;
    s.ca_file = settings_.online_ca;
    s.user = settings_.online_user;
    s.password = password_->text().toStdString();
    s.create_account = create_->isChecked();
    online_.connect(std::move(s));
}

void OnlineDialog::refresh() {
    const OnlineState s = online_.state();
    const bool offline = s == OnlineState::Offline;
    const bool ready = s == OnlineState::LoggedIn || s == OnlineState::Seeking;
    for (QWidget* w : {static_cast<QWidget*>(host_), static_cast<QWidget*>(port_), static_cast<QWidget*>(tls_),
                       static_cast<QWidget*>(user_), static_cast<QWidget*>(password_), static_cast<QWidget*>(create_)})
        w->setEnabled(offline);
    ca_->setEnabled(offline && tls_->isChecked());
    ca_browse_->setEnabled(offline && tls_->isChecked());
    connect_->setText(offline ? tr("Connect") : tr("Disconnect"));
    connect_->setEnabled(s != OnlineState::Connecting);
    opponent_->setEnabled(ready);
    challenge_->setEnabled(ready);
    matchmaking_->setEnabled(ready);
    challenges_->clear();
    for (const std::string& by : online_.challenges()) challenges_->addItem(qs(by));
    accept_->setEnabled(ready && challenges_->count() > 0);

    QString text;
    switch (s) {
        case OnlineState::Offline: text = tr("Not connected."); break;
        case OnlineState::Connecting: text = tr("Connecting…"); break;
        case OnlineState::LoggedIn: text = tr("Logged in as %1.").arg(qs(online_.user())); break;
        case OnlineState::Seeking: text = tr("Logged in as %1, waiting for an opponent…").arg(qs(online_.user())); break;
        case OnlineState::Playing:
            text = tr("Playing %1 as %2 (game %3).")
                       .arg(qs(online_.opponent_name()), online_.color() == Color::White ? tr("White") : tr("Black"))
                       .arg(online_.game_id());
            break;
    }
    state_->setText(text);
}

void OnlineDialog::online_state_changed(OnlineState) { refresh(); }
void OnlineDialog::online_message(const std::string& text) { log_->appendPlainText(qs(text)); }
void OnlineDialog::online_challenged(const std::string&) {
    refresh();
    if (!isVisible()) show();
    raise();
}
void OnlineDialog::online_game_over(const std::string&, const std::string&) { refresh(); }
