/**
 * @file online_dialog.hpp
 * @brief "Play a friend": invite a friend (your colour, the time control, a
 *        link to send) or join from the link they sent you.
 */

#pragma once

#include <QDialog>

#include "online/invite.hpp"
#include "online/session.hpp"

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

/** @brief Opened with open(), never exec(): the browser build can't block. */
class OnlineDialog final : public QDialog {
    Q_OBJECT
public:
    /** @brief Builds the dialog; nothing happens until a button is pressed. */
    explicit OnlineDialog(QWidget* parent = nullptr);

    /**
     * @brief Shows the link of the game just created, with Copy.
     * @param link The invite link.
     */
    void showInvite(const QString& link);

signals:
    /** @brief Invite was pressed: host a game with this setup (a random colour is already decided). */
    void hostRequested(chess::online::GameSetup setup);
    /** @brief Join was pressed with a valid link. */
    void joinRequested(chess::online::Invite invite);

private:
    QComboBox* colour_ = nullptr;
    QComboBox* time_ = nullptr;
    QLineEdit* link_out_ = nullptr;  // the invite to send
    QPushButton* copy_ = nullptr;
    QLineEdit* link_in_ = nullptr;   // the invite received
    QLabel* error_ = nullptr;
};
