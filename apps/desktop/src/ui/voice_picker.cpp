#include "voice_picker.h"

#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "../voices.h"
#include "icons.h"

namespace utts::reader {

namespace {

// On a row of a voice: its id, and that the row is a voice (the default voice has an empty id).
constexpr int kVoiceId = Qt::UserRole;
constexpr int kIsVoice = Qt::UserRole + 1;
// On a row of a language: its name, without the number of voices that the row shows after it.
constexpr int kLanguage = Qt::UserRole + 2;
// With no more voices than this, every language is shown open.
constexpr int kFewVoices = 12;

QString genderName(const QString & gender) {
    if (gender.compare(QLatin1String("female"), Qt::CaseInsensitive) == 0) return VoicePicker::tr("Female");
    if (gender.compare(QLatin1String("male"), Qt::CaseInsensitive) == 0) return VoicePicker::tr("Male");
    return gender;
}

}  // namespace

VoicePicker::VoicePicker(const VoiceCatalog & voices, const QString & current, QWidget * parent)
    : QDialog(parent), voices_(voices), current_(current) {
    setWindowTitle(tr("Choose a voice"));
    setWindowIcon(appIcon());
    resize(460, 520);

    filter_ = new QLineEdit(this);
    filter_->setAccessibleName(tr("Search the voices"));
    filter_->setPlaceholderText(tr("Search by name, language or model"));
    filter_->setClearButtonEnabled(true);
    auto * const label = new QLabel(tr("&Search:"), this);
    label->setBuddy(filter_);

    tree_ = new QTreeWidget(this);
    tree_->setAccessibleName(tr("Voices, by language"));
    tree_->setHeaderLabels({tr("Voice"), tr("Gender"), tr("Model")});
    tree_->setRootIsDecorated(true);
    tree_->setUniformRowHeights(true);
    tree_->setAllColumnsShowFocus(true);
    tree_->setExpandsOnDoubleClick(true);
    tree_->header()->setStretchLastSection(false);
    tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    tree_->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);

    auto * const buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    ok_ = buttons->button(QDialogButtonBox::Ok);
    listen_ = buttons->addButton(tr("&Listen"), QDialogButtonBox::ActionRole);
    listen_->setToolTip(tr("Read a short sentence with the selected voice"));
    listen_->setAutoDefault(false);
    listen_->hide();

    auto * const layout = new QVBoxLayout(this);
    layout->addWidget(label);
    layout->addWidget(filter_);
    layout->addWidget(tree_, 1);
    layout->addWidget(buttons);

    connect(filter_, &QLineEdit::textChanged, this, &VoicePicker::fill);
    connect(tree_, &QTreeWidget::currentItemChanged, this, &VoicePicker::selectionChanged);
    connect(tree_, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem * item) {
        if (isVoice(item)) accept();
    });
    connect(listen_, &QPushButton::clicked, this, [this] {
        if (isVoice(tree_->currentItem())) emit listenRequested(chosen());
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    fill();
    tree_->setFocus();
}

bool VoicePicker::isVoice(const QTreeWidgetItem * item) {
    return item && item->data(0, kIsVoice).toBool();
}

void VoicePicker::offerListening() {
    listen_->show();
}

void VoicePicker::fill() {
    const QString wanted = isVoice(tree_->currentItem()) ? tree_->currentItem()->data(0, kVoiceId).toString() : current_;
    const QString filter = filter_->text().trimmed();
    const bool several = voices_.severalModels();
    bool genders = false;
    for (const VoiceInfo & voice : voices_.voices()) genders = genders || !voice.gender.isEmpty();

    const QSignalBlocker blocker(tree_);
    tree_->clear();
    tree_->setColumnHidden(1, !genders);
    tree_->setColumnHidden(2, !several);
    QTreeWidgetItem * selected = nullptr;

    const QString default_name = tr("Default voice");
    if (filter.isEmpty() || default_name.contains(filter, Qt::CaseInsensitive)) {
        auto * const item = new QTreeWidgetItem(tree_, {default_name});
        item->setData(0, kVoiceId, QString());
        item->setData(0, kIsVoice, true);
        item->setToolTip(0, tr("The voice that the default model of the speech engine speaks with"));
        if (wanted.isEmpty()) selected = item;
    }

    // The voices come ordered by language and name: a language is a run of them.
    const bool open_all = !filter.isEmpty() || voices_.voices().size() <= kFewVoices;
    QTreeWidgetItem * group = nullptr;
    QString group_language;
    for (const VoiceInfo & voice : voices_.voices()) {
        const QString language = languageName(voice.language);
        const bool matches = filter.isEmpty() || voice.name.contains(filter, Qt::CaseInsensitive) ||
                             language.contains(filter, Qt::CaseInsensitive) || voice.language.contains(filter, Qt::CaseInsensitive) ||
                             voice.model.contains(filter, Qt::CaseInsensitive) || voice.id.contains(filter, Qt::CaseInsensitive);
        if (!matches) continue;
        if (!group || language != group_language) {
            group = new QTreeWidgetItem(tree_);
            group->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            group_language = language;
            group->setData(0, kLanguage, language);
            QFont bold = group->font(0);
            bold.setBold(true);
            group->setFont(0, bold);
            group->setFirstColumnSpanned(true);
        }
        auto * const item = new QTreeWidgetItem(group, {voice.name, genderName(voice.gender), voice.model});
        item->setData(0, kVoiceId, voice.id);
        item->setData(0, kIsVoice, true);
        item->setToolTip(0, tr("%1, %2 (%3)").arg(voice.name, language, voice.model));
        if (voice.id == wanted) selected = item;
    }
    for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
        QTreeWidgetItem * const language = tree_->topLevelItem(i);
        if (isVoice(language)) continue;
        // "Spanish (Spain) (3)": the number of voices is what a closed language has to say for itself.
        language->setText(0, tr("%1 (%2)").arg(language->data(0, kLanguage).toString()).arg(language->childCount()));
        language->setExpanded(open_all);
    }

    if (!selected && tree_->topLevelItemCount() > 0) {
        // Nothing of what was chosen is listed: the first voice there is.
        QTreeWidgetItem * const first = tree_->topLevelItem(0);
        selected = isVoice(first) || first->childCount() == 0 ? first : first->child(0);
    }
    if (selected) {
        if (selected->parent()) selected->parent()->setExpanded(true);
        tree_->setCurrentItem(selected);
        tree_->scrollToItem(selected, QAbstractItemView::PositionAtCenter);
    }
    selectionChanged();
}

void VoicePicker::selectionChanged() {
    const bool voice = isVoice(tree_->currentItem());
    ok_->setEnabled(voice);
    listen_->setEnabled(voice);
}

QString VoicePicker::chosen() const {
    return isVoice(tree_->currentItem()) ? tree_->currentItem()->data(0, kVoiceId).toString() : current_;
}

// ---- The button -------------------------------------------------------------------------------

VoiceButton::VoiceButton(const VoiceCatalog & voices, QWidget * parent) : QPushButton(parent), voices_(voices) {
    setToolTip(tr("Choose a voice: they are listed by language, with a search box"));
    setMinimumWidth(fontMetrics().horizontalAdvance(QStringLiteral("x")) * 30);
    connect(this, &QPushButton::clicked, this, &VoiceButton::choose);
    connect(&voices_, &VoiceCatalog::changed, this, &VoiceButton::sync);
    sync();
}

void VoiceButton::setVoice(const QString & voice) {
    voice_ = voice;
    sync();
}

void VoiceButton::sync() {
    const QString name = voices_.displayName(voice_);
    // The dots say that the button opens a window.
    setText(tr("%1...").arg(name));
    setAccessibleName(tr("Voice: %1").arg(name));
}

void VoiceButton::choose() {
    VoicePicker picker(voices_, voice_, window());
    picker.offerListening();
    connect(&picker, &VoicePicker::listenRequested, this, &VoiceButton::listenRequested);
    if (picker.exec() != QDialog::Accepted || picker.chosen() == voice_) return;
    voice_ = picker.chosen();
    sync();
    emit voiceChosen(voice_);
}

}  // namespace utts::reader
