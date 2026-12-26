// A list of the voices with a search box, for choosing one while a text is being read.
#pragma once

#include <QDialog>

class QLineEdit;
class QListWidget;

namespace utts::reader {

class VoiceCatalog;

class VoicePicker : public QDialog {
    Q_OBJECT

public:
    VoicePicker(const VoiceCatalog & voices, const QString & current, QWidget * parent = nullptr);
    // The id of the chosen voice; "" is the default voice of the service.
    QString chosen() const;

private:
    void fill();

    const VoiceCatalog & voices_;
    QString current_;
    QLineEdit * filter_ = nullptr;
    QListWidget * list_ = nullptr;
};

}  // namespace utts::reader
