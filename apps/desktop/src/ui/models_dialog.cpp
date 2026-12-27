#include "models_dialog.h"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSplitter>
#include <QTimer>
#include <QVBoxLayout>

#include "../models.h"
#include "../voices.h"
#include "icons.h"

namespace utts::reader {

namespace {

int percent_of(const ModelEntry & model) {
    if (model.bytes_total == 0) return 0;
    return static_cast<int>(qMin<quint64>(100, model.bytes_done * 100 / model.bytes_total));
}

// Whether an interrupted download left something of the model on the disk.
bool has_leftovers(const ModelEntry & model) {
    return !model.installed && !model.downloading() && model.bytes_done > 0 &&
           (model.download == QLatin1String("cancelled") || model.download == QLatin1String("failed"));
}

QString megabytes(quint64 bytes) { return QLocale().toString(static_cast<double>(bytes) / 1e6, 'f', 1); }

}  // namespace

QString ModelsDialog::commercialUse(const ModelEntry & model) {
    if (model.commercial_use == QLatin1String("yes")) return tr("Commercial use: allowed");
    if (model.commercial_use == QLatin1String("conditional")) return tr("Commercial use: allowed with conditions, see the license");
    if (model.commercial_use == QLatin1String("no")) return tr("Commercial use: not allowed");
    return tr("Commercial use: not stated, see the license");
}

QString ModelsDialog::stateText(const ModelEntry & model) {
    if (model.download == QLatin1String("queued")) return tr("Waiting to download");
    if (model.download == QLatin1String("downloading")) return tr("Downloading, %1 %").arg(percent_of(model));
    if (model.download == QLatin1String("verifying")) return tr("Checking the download");
    if (model.installed) return model.loaded ? tr("Installed, in use") : tr("Installed");
    if (model.download == QLatin1String("failed")) return tr("Not installed, the download failed");
    if (has_leftovers(model)) return tr("Not installed, download stopped at %1 %").arg(percent_of(model));
    return tr("Not installed");
}

ModelsDialog::ModelsDialog(ModelStore & store, QWidget * parent) : QDialog(parent), store_(store) {
    setWindowTitle(tr("Models"));
    setWindowIcon(appIcon());
    resize(780, 460);

    confirm_ = [this](const QString & title, const QString & text, const QString & action) {
        QMessageBox box(QMessageBox::Question, title, text, QMessageBox::Cancel, this);
        QPushButton * const agree = box.addButton(action, QMessageBox::AcceptRole);
        box.setDefaultButton(agree);
        box.exec();
        return box.clickedButton() == agree;
    };

    list_ = new QListWidget(this);
    list_->setObjectName(QStringLiteral("models_list"));
    list_->setAccessibleName(tr("Models"));

    title_ = new QLabel(this);
    QFont heading = title_->font();
    heading.setBold(true);
    heading.setPointSizeF(heading.pointSizeF() * 1.15);
    title_->setFont(heading);
    title_->setWordWrap(true);
    details_ = new QLabel(this);
    details_->setObjectName(QStringLiteral("model_details"));
    details_->setTextFormat(Qt::PlainText);
    details_->setWordWrap(true);
    details_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    // The address and the folder can be selected and copied.
    details_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);

    progress_ = new QProgressBar(this);
    progress_->setObjectName(QStringLiteral("model_progress"));
    progress_->setAccessibleName(tr("Download progress"));
    progress_->setRange(0, 1000);
    progress_text_ = new QLabel(this);
    progress_text_->setObjectName(QStringLiteral("model_progress_text"));
    problem_ = new QLabel(this);
    problem_->setObjectName(QStringLiteral("model_problem"));
    problem_->setTextFormat(Qt::PlainText);
    problem_->setWordWrap(true);
    problem_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    problem_->hide();

    download_ = new QPushButton(tr("&Download..."), this);
    download_->setObjectName(QStringLiteral("model_download"));
    cancel_ = new QPushButton(tr("&Stop the download"), this);
    cancel_->setObjectName(QStringLiteral("model_cancel"));
    remove_ = new QPushButton(tr("D&elete..."), this);
    remove_->setObjectName(QStringLiteral("model_remove"));
    refresh_ = new QPushButton(tr("Check &again"), this);
    refresh_->setObjectName(QStringLiteral("models_refresh"));
    refresh_->setToolTip(tr("Look again at what is installed"));
    folder_ = new QLabel(this);
    folder_->setObjectName(QStringLiteral("models_folder"));
    folder_->setTextFormat(Qt::PlainText);
    folder_->setWordWrap(true);
    folder_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    auto * const close = new QDialogButtonBox(QDialogButtonBox::Close, this);
    close->addButton(refresh_, QDialogButtonBox::ActionRole);

    auto * const right = new QWidget(this);
    auto * const right_layout = new QVBoxLayout(right);
    right_layout->setContentsMargins(6, 0, 0, 0);
    right_layout->addWidget(title_);
    right_layout->addWidget(details_, 1);
    right_layout->addWidget(problem_);
    right_layout->addWidget(progress_text_);
    right_layout->addWidget(progress_);
    auto * const actions = new QHBoxLayout;
    actions->addWidget(download_);
    actions->addWidget(cancel_);
    actions->addWidget(remove_);
    actions->addStretch(1);
    right_layout->addLayout(actions);

    auto * const splitter = new QSplitter(Qt::Horizontal, this);
    splitter->addWidget(list_);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 3);
    splitter->setSizes({300, 480});
    splitter->setChildrenCollapsible(false);

    auto * const layout = new QVBoxLayout(this);
    layout->addWidget(splitter, 1);
    layout->addWidget(folder_);
    layout->addWidget(close);

    connect(list_, &QListWidget::currentRowChanged, this, &ModelsDialog::showSelected);
    connect(download_, &QPushButton::clicked, this, &ModelsDialog::askDownload);
    connect(cancel_, &QPushButton::clicked, this, [this] {
        if (const QString id = selectedId(); !id.isEmpty()) store_.cancel(id);
    });
    connect(remove_, &QPushButton::clicked, this, &ModelsDialog::askRemove);
    connect(refresh_, &QPushButton::clicked, this, [this] {
        problem_->hide();
        store_.refresh();
    });
    connect(close, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(&store_, &ModelStore::changed, this, &ModelsDialog::reload);
    connect(&store_, &ModelStore::failed, this, [this](const QString & message) {
        problem_->setText(message);
        problem_->show();
    });

    reload();
    list_->setFocus();
}

QString ModelsDialog::selectedId() const {
    const QListWidgetItem * const item = list_->currentItem();
    return item ? item->data(Qt::UserRole).toString() : QString();
}

void ModelsDialog::select(const QString & id) {
    for (int row = 0; row < list_->count(); ++row) {
        if (list_->item(row)->data(Qt::UserRole).toString() == id) {
            list_->setCurrentRow(row);
            return;
        }
    }
}

void ModelsDialog::offerDownload(const QString & id) {
    pending_offer_ = id;
    offer_pending_ = true;
    if (store_.loaded()) reload();
}

void ModelsDialog::reload() {
    // The rows are kept and only rewritten, so that a screen reader is not told about a new
    // list twice a second while a download runs.
    const QList<ModelEntry> & models = store_.models();
    const QString keep = selectedId();
    const QSignalBlocker blocker(list_);
    while (list_->count() > models.size()) delete list_->takeItem(list_->count() - 1);
    while (list_->count() < models.size()) new QListWidgetItem(list_);
    for (int row = 0; row < models.size(); ++row) {
        const ModelEntry & model = models.at(row);
        QListWidgetItem * const item = list_->item(row);
        const QString text = tr("%1 - %2").arg(model.name, stateText(model));
        if (item->text() != text) item->setText(text);
        item->setData(Qt::UserRole, model.id);
    }
    if (!keep.isEmpty()) select(keep);
    if (!list_->currentItem() && list_->count() > 0) {
        const ModelEntry * const first = store_.defaultModel();
        if (first) select(first->id);
        if (!list_->currentItem()) list_->setCurrentRow(0);
    }
    folder_->setText(store_.folder().isEmpty() ? QString() : tr("Models are installed in %1").arg(store_.folder()));
    showSelected();

    if (offer_pending_ && store_.loaded()) {
        offer_pending_ = false;
        const ModelEntry * const wanted = pending_offer_.isEmpty() ? store_.defaultModel() : store_.find(pending_offer_);
        if (wanted) {
            select(wanted->id);
            showSelected();
            // Not from inside the answer of the service: the question waits for the user.
            if (download_->isEnabled()) QTimer::singleShot(0, this, &ModelsDialog::askDownload);
        }
    }
}

void ModelsDialog::showSelected() {
    const ModelEntry * const model = store_.find(selectedId());
    if (!model) {
        title_->setText(store_.loaded() ? tr("The service has no models in its catalog.") : tr("Asking the speech service..."));
        details_->clear();
        progress_->hide();
        progress_text_->hide();
        for (QPushButton * const button : {download_, cancel_, remove_}) button->setEnabled(false);
        return;
    }
    title_->setText(model->name);

    QStringList languages;
    for (const QString & tag : model->languages) languages.append(languageName(tag));
    languages.sort(Qt::CaseInsensitive);
    QStringList lines;
    if (!model->description.isEmpty()) lines << model->description << QString();
    lines << tr("State: %1").arg(stateText(*model));
    lines << tr("Size: %1").arg(dataSize(model->bytes));
    lines << tr("Voices: %1").arg(model->voices);
    if (!languages.isEmpty()) lines << tr("Languages: %1").arg(languages.join(tr(", ")));
    lines << tr("License: %1").arg(model->license.isEmpty() ? tr("not stated") : model->license);
    lines << commercialUse(*model);
    if (!model->license_notes.isEmpty()) lines << model->license_notes;
    if (!model->license_url.isEmpty()) lines << tr("About the model and its license: %1").arg(model->license_url);
    if (!model->source.isEmpty()) lines << tr("Downloaded from: %1").arg(model->source);
    if (!model->verified) lines << QString() << tr("This model has not been tried with this version of the program.");
    if (model->download == QLatin1String("failed") && !model->download_error.isEmpty()) {
        lines << QString() << tr("The download failed: %1").arg(model->download_error);
    }
    const QString details = lines.join(QLatin1Char('\n'));
    if (details_->text() != details) details_->setText(details);
    if (QListWidgetItem * const item = list_->currentItem()) item->setData(Qt::AccessibleDescriptionRole, details);

    const bool downloading = model->downloading();
    progress_->setVisible(downloading);
    progress_text_->setVisible(downloading);
    if (downloading) {
        progress_->setValue(model->bytes_total == 0 ? 0 : static_cast<int>(model->bytes_done * 1000 / model->bytes_total));
        QString text = tr("%1 of %2 MB").arg(megabytes(model->bytes_done), megabytes(model->bytes_total));
        if (model->download == QLatin1String("queued")) {
            text = tr("Waiting for another download to end");
        } else if (model->download == QLatin1String("verifying")) {
            text = tr("Checking that the file is the one the catalog names...");
        } else if (model->bytes_per_second > 0) {
            text += tr(", %1 MB/s").arg(megabytes(static_cast<quint64>(model->bytes_per_second)));
        }
        progress_text_->setText(text);
    }
    download_->setEnabled(!model->installed && !downloading && !model->source.isEmpty());
    download_->setText(has_leftovers(*model) ? tr("Continue the &download...") : tr("&Download..."));
    cancel_->setEnabled(downloading);
    remove_->setEnabled(!downloading && (model->installed || has_leftovers(*model)));
}

void ModelsDialog::askDownload() {
    const ModelEntry * const found = store_.find(selectedId());
    if (!found || found->installed || found->downloading() || found->source.isEmpty()) return;
    const ModelEntry model = *found;  // the list may change while the question is open
    QStringList lines;
    lines << tr("Download %1?").arg(model.name) << QString();
    lines << tr("Size: %1").arg(dataSize(model.bytes));
    lines << tr("License: %1").arg(model.license.isEmpty() ? tr("not stated") : model.license);
    lines << commercialUse(model);
    lines << tr("From: %1").arg(model.source);
    if (!store_.folder().isEmpty()) lines << tr("Into: %1").arg(store_.folder());
    if (!model.license_notes.isEmpty()) lines << QString() << model.license_notes;
    lines << QString()
          << tr("The file is checked against the checksum in the program's catalog before it is installed. "
                "The download can be stopped and continued later.");
    if (!confirm_(tr("Download a model"), lines.join(QLatin1Char('\n')), tr("Download"))) return;
    problem_->hide();
    store_.download(model.id);
}

void ModelsDialog::askRemove() {
    const ModelEntry * const found = store_.find(selectedId());
    if (!found || found->downloading()) return;
    const ModelEntry model = *found;
    const QString text = model.installed
                             ? tr("Delete %1 from this computer?\n\nIts files (%2) are deleted from %3. Its voices stop being "
                                  "available until it is downloaded again.")
                                   .arg(model.name, dataSize(model.bytes), store_.folder())
                             : tr("Delete what was downloaded of %1?\n\nA later download starts from the beginning.").arg(model.name);
    if (!confirm_(tr("Delete a model"), text, tr("Delete"))) return;
    problem_->hide();
    store_.remove(model.id);
}

}  // namespace utts::reader
