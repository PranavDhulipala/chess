#include "ui/games_panel.hpp"

#include <QDateTime>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTimeZone>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "ui/style.hpp"

using namespace chess;
using ui::qs;

GamesPanel::GamesPanel(GamesController& games, QString location, QWidget* parent)
    : QWidget(parent), games_(games), location_(std::move(location)) {
    auto* layout = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("Every finished game is saved here. Open one to replay it move by move."));
    intro->setWordWrap(true);
    layout->addWidget(intro);

    list_ = new QTreeWidget;
    list_->setHeaderLabels({tr("Date"), tr("White"), tr("Black"), tr("Result"), tr("Moves"), tr("Event")});
    list_->setRootIsDecorated(false);
    list_->setAlternatingRowColors(true);
    list_->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    list_->header()->setStretchLastSection(true);
    layout->addWidget(list_, 1);

    auto* row = new QHBoxLayout;
    open_ = new QPushButton(tr("Open"));
    auto* import = new QPushButton(tr("Import…"));
    export_one_ = new QPushButton(tr("Export…"));
    auto* export_all = new QPushButton(tr("Export all…"));
    auto* reload = new QPushButton(tr("Refresh"));
    import->setToolTip(tr("Add the games of a PGN file"));
    export_one_->setToolTip(tr("Save the selected game as PGN"));
    export_all->setToolTip(tr("Save every game in one PGN file"));
    for (auto* b : {open_, import, export_one_, export_all, reload}) row->addWidget(b);
    layout->addLayout(row);
    info_ = new QLabel;
    info_->setWordWrap(true);
    info_->setStyleSheet("color: gray");
    layout->addWidget(info_);

    connect(open_, &QPushButton::clicked, this, [this] {
        if (const qint64 id = selectedId(); id > 0) emit openRequested(id);
    });
    connect(list_, &QTreeWidget::itemDoubleClicked, this, [this] {
        if (const qint64 id = selectedId(); id > 0) emit openRequested(id);
    });
    connect(list_, &QTreeWidget::itemSelectionChanged, this, [this] {
        open_->setEnabled(selectedId() > 0);
        export_one_->setEnabled(selectedId() > 0);
    });
    connect(import, &QPushButton::clicked, this, &GamesPanel::importPgn);
    connect(export_one_, &QPushButton::clicked, this, [this] { exportPgn(false); });
    connect(export_all, &QPushButton::clicked, this, [this] { exportPgn(true); });
    connect(reload, &QPushButton::clicked, this, &GamesPanel::refresh);
    refresh();
}

void GamesPanel::refresh() {
    list_->clear();
    const auto games = games_.list();
    if (!games) {
        info_->setText(tr("Cannot read the game database: %1").arg(qs(games.error())));
        return;
    }
    for (const auto& g : *games) {
        // The database stores UTC ("YYYY-MM-DD HH:MM"); show local time.
        QString date = qs(g.date);
        QDateTime when = QDateTime::fromString(date, QStringLiteral("yyyy-MM-dd HH:mm"));
        if (when.isValid()) {
            when.setTimeZone(QTimeZone::utc());
            date = when.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm"));
        }
        auto* item = new QTreeWidgetItem({date, qs(g.white), qs(g.black), qs(g.result),
                                          QString::number((g.plies + 1) / 2), qs(g.event)});
        item->setData(0, Qt::UserRole, static_cast<qint64>(g.id));
        list_->addTopLevelItem(item);
    }
    if (list_->topLevelItemCount() > 0) list_->setCurrentItem(list_->topLevelItem(0));
    open_->setEnabled(selectedId() > 0);
    export_one_->setEnabled(selectedId() > 0);
    info_->setText(tr("%n game(s) in %1", nullptr, list_->topLevelItemCount()).arg(location_));
}

int GamesPanel::count() const { return list_->topLevelItemCount(); }

qint64 GamesPanel::selectedId() const {
    const QTreeWidgetItem* item = list_->currentItem();
    return item ? item->data(0, Qt::UserRole).toLongLong() : 0;
}

void GamesPanel::importPgn() {
    const QString file = QFileDialog::getOpenFileName(this, tr("Import PGN"), {}, tr("PGN files (*.pgn);;All files (*)"));
    if (file.isEmpty()) return;
    QFile in(file);
    if (!in.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, tr("Import PGN"), tr("Cannot read %1.").arg(file));
        return;
    }
    const QByteArray text = in.readAll();
    const auto added = games_.import_pgn(std::string_view(text.constData(), static_cast<std::size_t>(text.size())));
    refresh();
    if (!added) QMessageBox::warning(this, tr("Import PGN"), qs(added.error()));
    else info_->setText(tr("Imported %n game(s).", nullptr, *added));
}

void GamesPanel::exportPgn(bool all) {
    const qint64 id = selectedId();
    if (!all && id <= 0) return;
    const auto pgn = all ? games_.export_all_pgn() : games_.export_pgn(id);
    if (!pgn) {
        QMessageBox::warning(this, tr("Export PGN"), qs(pgn.error()));
        return;
    }
    const QString file = QFileDialog::getSaveFileName(this, tr("Export PGN"), all ? "games.pgn" : QString("game-%1.pgn").arg(id),
                                                      tr("PGN files (*.pgn)"));
    if (file.isEmpty()) return;
    QFile out(file);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
        out.write(pgn->data(), static_cast<qint64>(pgn->size())) != static_cast<qint64>(pgn->size())) {
        QMessageBox::warning(this, tr("Export PGN"), tr("Cannot write %1.").arg(file));
        return;
    }
    info_->setText(tr("Saved %1.").arg(file));
}
