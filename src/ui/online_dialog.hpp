#pragma once
// "Play online": a thin Qt view over OnlineGameController (src/app). It
// collects the server, TLS and account details, shows progress and incoming
// challenges, and calls connect() / seek() / disconnect(). Everything it
// shows comes from OnlineListener callbacks, on the UI thread.
//
// Built only when chess_net is (CHESSCPP_HAS_ONLINE).

#include <QDialog>

#include "app/online_game_controller.hpp"
#include "app/settings.hpp"

class QCheckBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;

class OnlineDialog final : public QDialog, private chess::OnlineListener {
    Q_OBJECT
public:
    OnlineDialog(chess::OnlineGameController& online, chess::AppSettings& settings, QWidget* parent = nullptr);
    ~OnlineDialog() override;

    // For --screenshot: fill in and press Connect.
    void connectAs(const QString& host, const QString& port, const QString& user, const QString& password, bool create);
    void challenge(const QString& opponent);

signals:
    void settingsChanged();  // host, port, TLS or user changed: save them

private:
    void online_state_changed(chess::OnlineState s) override;
    void online_message(const std::string& text) override;
    void online_challenged(const std::string& by) override;
    void online_game_over(const std::string& result, const std::string& reason) override;

    void onConnect();
    void refresh();

    chess::OnlineGameController& online_;
    chess::AppSettings& settings_;
    QLineEdit* host_ = nullptr;
    QLineEdit* port_ = nullptr;
    QCheckBox* tls_ = nullptr;
    QLineEdit* ca_ = nullptr;
    QPushButton* ca_browse_ = nullptr;
    QLineEdit* user_ = nullptr;
    QLineEdit* password_ = nullptr;
    QCheckBox* create_ = nullptr;
    QPushButton* connect_ = nullptr;
    QLineEdit* opponent_ = nullptr;
    QPushButton* challenge_ = nullptr;
    QPushButton* matchmaking_ = nullptr;
    QListWidget* challenges_ = nullptr;
    QPushButton* accept_ = nullptr;
    QLabel* state_ = nullptr;
    QPlainTextEdit* log_ = nullptr;
};
