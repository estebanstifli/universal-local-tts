#include "voice_picker.h"

#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

#include "../voices.h"
#include "icons.h"

namespace utts::reader {

VoicePicker::VoicePicker(const VoiceCatalog & voices, const QString & current, QWidget * parent)
    : QDialog(parent), voices_(voices), current_(current) {
    setWindowTitle(tr("Choose a voice"));
    setWindowIcon(appIcon());
    resize(360, 440);

    filter_ = new QLineEdit(this);
    filter_->setAccessibleName(tr("Search the voices"));
    filter_->setPlaceholderText(tr("Search by name or language"));
    filter_->setClearButtonEnabled(true);
    auto * const label = new QLabel(tr("&Search:"), this);
    label->setBuddy(filter_);
    list_ = new QListWidget(this);
    list_->setAccessibleName(tr("Voices"));
    auto * const buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);

    auto * const layout = new QVBoxLayout(this);
    layout->addWidget(label);
    layout->addWidget(filter_);
    layout->addWidget(list_, 1);
    layout->addWidget(buttons);

    connect(filter_, &QLineEdit::textChanged, this, &VoicePicker::fill);
    connect(list_, &QListWidget::itemActivated, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    fill();
    list_->setFocus();
}

void VoicePicker::fill() {
    const QString wanted = list_->currentItem() ? list_->currentItem()->data(Qt::UserRole).toString() : current_;
    const QString filter = filter_->text().trimmed();
    list_->clear();
    const auto add = [&](const QString & text, const QString & id) {
        if (!filter.isEmpty() && !text.contains(filter, Qt::CaseInsensitive)) return;
        auto * const item = new QListWidgetItem(text, list_);
        item->setData(Qt::UserRole, id);
        if (id == wanted) list_->setCurrentItem(item);
    };
    add(tr("Default voice"), QString());
    const bool several = voices_.severalModels();
    for (const VoiceInfo & voice : voices_.voices()) {
        const QString label = tr("%1 - %2").arg(languageName(voice.language), voice.name);
        add(several ? tr("%1 (%2)").arg(label, voice.model) : label, voice.id);
    }
    if (!list_->currentItem() && list_->count() > 0) list_->setCurrentRow(0);
}

QString VoicePicker::chosen() const {
    return list_->currentItem() ? list_->currentItem()->data(Qt::UserRole).toString() : current_;
}

}  // namespace utts::reader
