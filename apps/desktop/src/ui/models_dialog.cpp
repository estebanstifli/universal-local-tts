#include "models_dialog.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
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

bool ModelsDialog::speaksWithRecordings(const ModelEntry & model) {
    // What the service found when it tried the model, and the word of the catalog until then.
    if (model.installed && model.prepared == QLatin1String("ready")) return model.recorded_voices;
    return model.clones && !model.unusable();
}

QString ModelsDialog::recordedVoicePhrase() { return tr("recorded voice"); }

void ModelsDialog::showRecordedVoiceModels() {
    search_->setText(recordedVoicePhrase());
    search_->setFocus();
}

QString ModelsDialog::stateText(const ModelEntry & model) {
    if (model.download == QLatin1String("queued")) return tr("Waiting to download");
    if (model.download == QLatin1String("downloading")) return tr("Downloading, %1 %").arg(percent_of(model));
    if (model.download == QLatin1String("verifying")) return tr("Checking the download");
    if (model.built_in) return model.loaded ? tr("Part of the system, in use") : tr("Part of the system");
    if (model.preparing()) return tr("Installed, being tried");
    if (model.unusable()) return tr("Installed, does not work here");
    if (model.installed) return model.loaded ? tr("Installed, in use") : tr("Installed");
    if (model.download == QLatin1String("failed")) return tr("Not installed, the download failed");
    if (has_leftovers(model)) return tr("Not installed, download stopped at %1 %").arg(percent_of(model));
    return tr("Not installed");
}

ModelsDialog::ModelsDialog(ModelStore & store, QWidget * parent) : QDialog(parent), store_(store) {
    setWindowTitle(tr("Models"));
    setWindowIcon(appIcon());
    resize(800, 520);

    confirm_ = [this](const QString & title, const QString & text, const QString & action) {
        QMessageBox box(QMessageBox::Question, title, text, QMessageBox::Cancel, this);
        QPushButton * const agree = box.addButton(action, QMessageBox::AcceptRole);
        box.setDefaultButton(agree);
        box.exec();
        return box.clickedButton() == agree;
    };
    choose_folder_ = [this](const QString & current) {
        return QFileDialog::getExistingDirectory(this, tr("Folder for the models"), current);
    };

    list_ = new QListWidget(this);
    list_->setObjectName(QStringLiteral("models_list"));
    list_->setAccessibleName(tr("Models"));
    // There are a couple of hundred of them: a name, a language or a license finds one.
    search_ = new QLineEdit(this);
    search_->setObjectName(QStringLiteral("models_search"));
    search_->setClearButtonEnabled(true);
    search_->setPlaceholderText(tr("Search by name, language or license, or \"recorded voice\""));
    search_->setAccessibleName(tr("Search the models"));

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
    prepare_ = new QPushButton(tr("&Try it again"), this);
    prepare_->setObjectName(QStringLiteral("model_prepare"));
    prepare_->setToolTip(tr("Load the model and have it say a sentence, to find out again whether and how it works here"));
    const auto picture = [](QPushButton * button, Picture which) {
        button->setIcon(pictureIcon(which));
        button->setIconSize(QSize(20, 20));
    };
    picture(download_, Picture::Download);
    picture(cancel_, Picture::Stop);
    picture(remove_, Picture::Trash);
    picture(prepare_, Picture::Play);
    refresh_ = new QPushButton(tr("Check &again"), this);
    refresh_->setObjectName(QStringLiteral("models_refresh"));
    refresh_->setToolTip(tr("Look again at what is installed"));
    folder_ = new QLabel(this);
    folder_->setObjectName(QStringLiteral("models_folder"));
    folder_->setTextFormat(Qt::PlainText);
    folder_->setWordWrap(true);
    folder_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    change_folder_ = new QPushButton(tr("Change &folder..."), this);
    change_folder_->setObjectName(QStringLiteral("models_change_folder"));
    change_folder_->setToolTip(tr("Keep the models in another folder, on any drive. The ones that are installed are moved there."));
    picture(change_folder_, Picture::Folder);
    auto * const close = new QDialogButtonBox(QDialogButtonBox::Close, this);
    close->addButton(refresh_, QDialogButtonBox::ActionRole);

    auto * const right = new QWidget(this);
    auto * const right_layout = new QVBoxLayout(right);
    right_layout->setContentsMargins(6, 0, 0, 0);
    right_layout->addWidget(title_);
    // What is known of a model can be more than the window is tall: it scrolls.
    auto * const details_area = new QScrollArea(right);
    details_area->setFrameShape(QFrame::NoFrame);
    details_area->setWidgetResizable(true);
    details_area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    details_area->setFocusPolicy(Qt::NoFocus);
    details_area->setWidget(details_);
    details_area->viewport()->setAutoFillBackground(false);
    details_->setAutoFillBackground(false);
    right_layout->addWidget(details_area, 1);
    right_layout->addWidget(problem_);
    right_layout->addWidget(progress_text_);
    right_layout->addWidget(progress_);
    auto * const actions = new QHBoxLayout;
    actions->addWidget(download_);
    actions->addWidget(cancel_);
    actions->addWidget(remove_);
    actions->addWidget(prepare_);
    actions->addStretch(1);
    right_layout->addLayout(actions);

    auto * const left = new QWidget(this);
    auto * const left_layout = new QVBoxLayout(left);
    left_layout->setContentsMargins(0, 0, 0, 0);
    left_layout->addWidget(search_);
    left_layout->addWidget(list_, 1);

    auto * const splitter = new QSplitter(Qt::Horizontal, this);
    splitter->addWidget(left);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 3);
    splitter->setSizes({300, 480});
    splitter->setChildrenCollapsible(false);

    auto * const layout = new QVBoxLayout(this);
    layout->addWidget(splitter, 1);
    auto * const folder_row = new QHBoxLayout;
    folder_row->addWidget(folder_, 1);
    folder_row->addWidget(change_folder_, 0, Qt::AlignTop);
    layout->addLayout(folder_row);
    layout->addWidget(close);

    connect(list_, &QListWidget::currentRowChanged, this, &ModelsDialog::showSelected);
    connect(download_, &QPushButton::clicked, this, &ModelsDialog::askDownload);
    connect(cancel_, &QPushButton::clicked, this, [this] {
        if (const QString id = selectedId(); !id.isEmpty()) store_.cancel(id);
    });
    connect(remove_, &QPushButton::clicked, this, &ModelsDialog::askRemove);
    connect(prepare_, &QPushButton::clicked, this, [this] {
        if (const QString id = selectedId(); !id.isEmpty()) store_.prepare(id);
    });
    connect(search_, &QLineEdit::textChanged, this, &ModelsDialog::reload);
    connect(change_folder_, &QPushButton::clicked, this, &ModelsDialog::askFolder);
    connect(refresh_, &QPushButton::clicked, this, [this] {
        problem_->hide();
        store_.refresh();
    });
    connect(close, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(&store_, &ModelStore::changed, this, &ModelsDialog::reload);
    connect(&store_, &ModelStore::failed, this, &ModelsDialog::say);
    connect(&store_, &ModelStore::folderRefused, this,
            [this](const QString & message) { say(tr("The folder was not changed: %1").arg(message)); });
    connect(&store_, &ModelStore::folderMoved, this, [this](const FolderMove & move) {
        if (!move.changed) return;
        const auto name_of = [this](const QString & id) {
            const ModelEntry * const model = store_.find(id);
            return model ? model->name : id;
        };
        QStringList lines;
        if (move.moved.isEmpty()) {
            lines << tr("Models are installed in %1 from now on.").arg(move.to);
        } else {
            QStringList names;
            for (const QString & id : move.moved) names << name_of(id);
            lines << tr("Moved to %1: %2 (%3).").arg(move.to, names.join(tr(", ")), dataSize(move.bytes));
        }
        for (const auto & [id, reason] : move.left) lines << tr("%1 stayed in %2: %3").arg(name_of(id), move.from, reason);
        say(lines.join(QLatin1Char('\n')));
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
    // What is on this computer, or on its way, comes first; then the catalog's order, which has
    // the models this project tried before the ones it only lists.
    QList<const ModelEntry *> models;
    const QStringList words = search_->text().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const auto matches = [&](const ModelEntry & model) {
        if (words.isEmpty()) return true;
        QString about = model.name + QLatin1Char(' ') + model.id + QLatin1Char(' ') + model.license;
        // The models that speak with the voice of a recording are found by saying so.
        if (speaksWithRecordings(model)) about += QLatin1Char(' ') + recordedVoicePhrase();
        for (const QString & tag : model.languages) about += QLatin1Char(' ') + tag + QLatin1Char(' ') + languageName(tag);
        return std::all_of(words.begin(), words.end(), [&](const QString & word) { return about.contains(word, Qt::CaseInsensitive); });
    };
    for (const bool here : {true, false}) {
        for (const ModelEntry & model : store_.models()) {
            if ((model.installed || model.downloading()) == here && matches(model)) models.append(&model);
        }
    }
    const QString keep = selectedId();
    const QSignalBlocker blocker(list_);
    while (list_->count() > models.size()) delete list_->takeItem(list_->count() - 1);
    while (list_->count() < models.size()) new QListWidgetItem(list_);
    for (int row = 0; row < models.size(); ++row) {
        const ModelEntry & model = *models.at(row);
        QListWidgetItem * const item = list_->item(row);
        const QString text = tr("%1 - %2").arg(model.name, stateText(model));
        if (item->text() != text) item->setText(text);
        item->setData(Qt::UserRole, model.id);
    }
    if (!keep.isEmpty()) select(keep);
    if (!list_->currentItem() && list_->count() > 0) {
        const ModelEntry * const first = store_.defaultModel();
        if (first && search_->text().isEmpty()) select(first->id);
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

void ModelsDialog::say(const QString & message) {
    problem_->setText(message);
    problem_->show();
}

void ModelsDialog::showSelected() {
    const ModelEntry * const model = store_.find(selectedId());
    // Nothing is downloaded or deleted, nor the folder changed again, while the models move.
    const bool moving = store_.moving();
    change_folder_->setEnabled(store_.loaded() && !moving && !store_.downloading());
    if (!model) {
        title_->setText(!store_.loaded()            ? tr("Asking the speech service...")
                        : store_.models().isEmpty() ? tr("The service has no models in its catalog.")
                                                    : tr("No model is called that."));
        details_->clear();
        progress_->hide();
        progress_text_->hide();
        for (QPushButton * const button : {download_, cancel_, remove_, prepare_}) button->setEnabled(false);
        return;
    }
    title_->setText(model->name);

    QStringList languages;
    for (const QString & tag : model->languages) languages.append(languageName(tag));
    languages.sort(Qt::CaseInsensitive);
    QStringList lines;
    if (!model->description.isEmpty()) lines << model->description << QString();
    lines << tr("State: %1").arg(stateText(*model));
    if (!model->built_in) lines << tr("Size: %1").arg(dataSize(model->bytes));
    lines << tr("Voices: %1").arg(model->voices);
    // Before the download, when it helps to choose; afterwards the lines below say what was found.
    if (model->clones && !model->installed) lines << tr("Speaks with a recorded voice: yes (it copies the voice of a recording)");
    if (!languages.isEmpty()) lines << tr("Languages: %1").arg(languages.join(tr(", ")));
    lines << tr("License: %1").arg(model->license.isEmpty() ? tr("not stated") : model->license);
    if (!model->built_in) lines << commercialUse(*model);
    if (!model->license_notes.isEmpty()) lines << model->license_notes;
    if (!model->license_url.isEmpty()) lines << tr("About the model and its license: %1").arg(model->license_url);
    if (!model->source.isEmpty()) lines << tr("Downloaded from: %1").arg(model->source);
    if (!model->verified) {
        lines << QString()
              << tr("Nobody at this project has tried this model: it is listed as the speech engine describes it. "
                    "After the download it is loaded and asked for a sentence, to find out whether and how it works on this computer.");
    }
    if (model->unusable()) {
        lines << QString() << tr("It does not work here: %1").arg(model->prepare_error);
    } else if (model->installed && model->prepared == QLatin1String("ready")) {
        if (model->recorded_voices) {
            lines << QString()
                  << (model->own_voices ? tr("It also speaks with the voice of a recording.")
                                        : tr("It has no voice of its own: it speaks with the voice of a recording."));
        }
        if (!model->prepare_backend.isEmpty()) lines << tr("Tried on: %1").arg(model->prepare_backend);
        if (model->cut_short) {
            lines << tr("When it was tried it stopped before the end of its sentence: it may cut what it reads.");
        }
    }
    if (model->download == QLatin1String("failed") && !model->download_error.isEmpty()) {
        lines << QString() << tr("The download failed: %1").arg(model->download_error);
    }
    const QString details = lines.join(QLatin1Char('\n'));
    if (details_->text() != details) details_->setText(details);
    if (QListWidgetItem * const item = list_->currentItem()) item->setData(Qt::AccessibleDescriptionRole, details);

    const bool downloading = model->downloading();
    progress_->setVisible(downloading || moving);
    progress_text_->setVisible(downloading || moving);
    // How far a move is cannot be told: the bar only shows that it is under way.
    if (moving != (progress_->maximum() == 0)) progress_->setRange(0, moving ? 0 : 1000);
    if (moving) {
        progress_text_->setText(tr("Moving the models to their new folder..."));
    } else if (downloading) {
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
    download_->setEnabled(!moving && !model->installed && !downloading && !model->source.isEmpty());
    download_->setText(has_leftovers(*model) ? tr("Continue the &download...") : tr("&Download..."));
    cancel_->setEnabled(downloading);
    remove_->setEnabled(!moving && !downloading && !model->built_in && (model->installed || has_leftovers(*model)));
    prepare_->setEnabled(!moving && model->installed && !model->built_in && !model->preparing());
}

void ModelsDialog::askFolder() {
    if (!store_.loaded() || store_.moving() || store_.downloading()) return;
    const QString current = store_.folder();
    const QString chosen = choose_folder_ ? choose_folder_(current) : QString();
    if (chosen.isEmpty()) return;
    const QString folder = QDir::toNativeSeparators(QDir(chosen).absolutePath());
    if (QDir(folder) == QDir(current)) return;

    QStringList names;
    quint64 bytes = 0;
    for (const ModelEntry & model : store_.models()) {
        if (!model.installed || model.built_in) continue;  // the voices of the system are in no folder
        names << model.name;
        bytes += model.bytes;
    }
    QStringList lines;
    lines << tr("Keep the models in %1?").arg(folder) << QString();
    if (names.isEmpty()) {
        lines << tr("Models that are downloaded from now on are installed there.");
    } else {
        lines << tr("The installed models (%1, %2) are moved there from %3. On another drive that takes as long as copying "
                    "them, and nothing can be read until it is done.")
                     .arg(names.join(tr(", ")), dataSize(bytes), current);
    }
    lines << tr("Every program that speaks through the speech service finds them there.");
    if (!confirm_(tr("Folder for the models"), lines.join(QLatin1Char('\n')), names.isEmpty() ? tr("Use this folder") : tr("Move"))) {
        return;
    }
    problem_->hide();
    store_.moveFolder(folder);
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
