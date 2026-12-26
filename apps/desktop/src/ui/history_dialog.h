// The texts that were read: search, read again, copy, save as audio, delete.
#pragma once

#include <QDialog>

#include "../history.h"

class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;

namespace utts::reader {

class VoiceCatalog;

class HistoryDialog : public QDialog {
    Q_OBJECT

public:
    HistoryDialog(History & history, const VoiceCatalog & voices, QWidget * parent = nullptr);
    void reload();

signals:
    void readRequested(const QString & text);
    void exportRequested(const QString & text);

private:
    void showSelected();
    qint64 selectedId() const;

    History & history_;
    const VoiceCatalog & voices_;
    QLineEdit * filter_ = nullptr;
    QListWidget * list_ = nullptr;
    QPlainTextEdit * preview_ = nullptr;
    QLabel * details_ = nullptr;
    QPushButton * read_ = nullptr;
    QPushButton * copy_ = nullptr;
    QPushButton * export_ = nullptr;
    QPushButton * remove_ = nullptr;
};

}  // namespace utts::reader
