#include "history_dialog.h"

#include <QClipboard>
#include <QDialogButtonBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QVBoxLayout>

#include "../voices.h"
#include "icons.h"

namespace utts::reader {

namespace {

QString source_name(const QString & source) {
    if (source == QLatin1String("selection")) return HistoryDialog::tr("selected text");
    if (source == QLatin1String("clipboard")) return HistoryDialog::tr("clipboard");
    if (source == QLatin1String("file")) return HistoryDialog::tr("text file");
    if (source == QLatin1String("window")) return HistoryDialog::tr("typed text");
    return source;
}

}  // namespace

HistoryDialog::HistoryDialog(History & history, const VoiceCatalog & voices, QWidget * parent)
    : QDialog(parent), history_(history), voices_(voices) {
    setWindowTitle(tr("History"));
    resize(760, 480);

    filter_ = new QLineEdit(this);
    filter_->setAccessibleName(tr("Search the history"));
    filter_->setPlaceholderText(tr("Search"));
    filter_->setClearButtonEnabled(true);
    auto * const filter_label = new QLabel(tr("&Search:"), this);
    filter_label->setBuddy(filter_);

    list_ = new QListWidget(this);
    list_->setAccessibleName(tr("Texts that were read"));
    list_->setTextElideMode(Qt::ElideRight);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);  // long texts are cut short, not scrolled sideways
    list_->setUniformItemSizes(true);

    preview_ = new QPlainTextEdit(this);
    preview_->setAccessibleName(tr("Selected text"));
    preview_->setReadOnly(true);
    preview_->setTabChangesFocus(true);
    details_ = new QLabel(this);

    read_ = new QPushButton(tr("&Read again"), this);
    copy_ = new QPushButton(tr("&Copy text"), this);
    export_ = new QPushButton(tr("Save as &audio..."), this);
    remove_ = new QPushButton(tr("&Delete"), this);
    const auto picture = [](QPushButton * button, Picture which) {
        button->setIcon(pictureIcon(which));
        button->setIconSize(QSize(20, 20));
    };
    picture(read_, Picture::Play);
    picture(copy_, Picture::Clipboard);
    picture(export_, Picture::SaveAudio);
    picture(remove_, Picture::Trash);
    auto * const close = new QDialogButtonBox(QDialogButtonBox::Close, this);

    auto * const right = new QWidget(this);
    auto * const right_layout = new QVBoxLayout(right);
    right_layout->setContentsMargins(0, 0, 0, 0);
    right_layout->addWidget(details_);
    right_layout->addWidget(preview_, 1);
    auto * const actions = new QHBoxLayout;
    actions->addWidget(read_);
    actions->addWidget(copy_);
    actions->addWidget(export_);
    actions->addWidget(remove_);
    actions->addStretch(1);
    right_layout->addLayout(actions);

    auto * const splitter = new QSplitter(Qt::Horizontal, this);
    splitter->addWidget(list_);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 3);
    splitter->setSizes({320, 440});

    auto * const top = new QHBoxLayout;
    top->addWidget(filter_label);
    top->addWidget(filter_, 1);
    auto * const layout = new QVBoxLayout(this);
    layout->addLayout(top);
    layout->addWidget(splitter, 1);
    layout->addWidget(close);

    connect(filter_, &QLineEdit::textChanged, this, &HistoryDialog::reload);
    connect(list_, &QListWidget::currentRowChanged, this, &HistoryDialog::showSelected);
    connect(list_, &QListWidget::itemActivated, this, [this] { read_->click(); });
    connect(read_, &QPushButton::clicked, this, [this] {
        if (const auto entry = history_.get(selectedId())) emit readRequested(entry->text);
    });
    connect(copy_, &QPushButton::clicked, this, [this] {
        if (const auto entry = history_.get(selectedId())) QGuiApplication::clipboard()->setText(entry->text);
    });
    connect(export_, &QPushButton::clicked, this, [this] {
        if (const auto entry = history_.get(selectedId())) emit exportRequested(entry->text);
    });
    connect(remove_, &QPushButton::clicked, this, [this] {
        const qint64 id = selectedId();
        if (id == 0) return;
        const int row = list_->currentRow();
        history_.remove(id);
        reload();
        list_->setCurrentRow(qMin(row, list_->count() - 1));
    });
    connect(close, &QDialogButtonBox::rejected, this, &QDialog::reject);

    reload();
}

qint64 HistoryDialog::selectedId() const {
    const QListWidgetItem * const item = list_->currentItem();
    return item ? item->data(Qt::UserRole).toLongLong() : 0;
}

void HistoryDialog::reload() {
    const qint64 keep = selectedId();
    list_->clear();
    const QLocale locale;
    QList<HistoryEntry> entries;
    try {
        entries = history_.list(filter_->text().trimmed());
    } catch (const std::exception & e) {
        QMessageBox::warning(this, tr("History"), QString::fromUtf8(e.what()));
    }
    for (const HistoryEntry & entry : entries) {
        const QString when = locale.toString(entry.created.toLocalTime(), QLocale::ShortFormat);
        auto * const item = new QListWidgetItem(tr("%1  %2").arg(when, entry.text.simplified().left(120)), list_);
        item->setData(Qt::UserRole, entry.id);
        if (entry.id == keep) list_->setCurrentItem(item);
    }
    if (!list_->currentItem() && list_->count() > 0) list_->setCurrentRow(0);
    showSelected();
}

void HistoryDialog::showSelected() {
    const auto entry = history_.get(selectedId());
    for (QPushButton * const button : {read_, copy_, export_, remove_}) button->setEnabled(entry.has_value());
    if (!entry) {
        preview_->clear();
        details_->setText(list_->count() == 0 ? tr("The history is empty.") : QString());
        return;
    }
    preview_->setPlainText(entry->text);
    details_->setText(tr("%1, %2, %3 characters")
                          .arg(source_name(entry->source), voices_.displayName(entry->voice))
                          .arg(entry->text.size()));
}

}  // namespace utts::reader
