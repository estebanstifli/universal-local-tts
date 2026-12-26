#include "text_file.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QStringDecoder>

#include "utts/core/text/text.h"

namespace utts::reader {

std::optional<QString> loadTextFile(const QString & path, QString * error) {
    const auto fail = [error](const QString & message) -> std::optional<QString> {
        if (error) *error = message;
        return std::nullopt;
    };
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(QCoreApplication::translate("TextFile", "The file could not be opened: %1").arg(file.errorString()));
    }
    if (file.size() > kMaxTextFileBytes) {
        return fail(QCoreApplication::translate("TextFile", "The file is larger than %1 MB.").arg(kMaxTextFileBytes / (1024 * 1024)));
    }
    // Not more than the limit even if the file grows while it is read.
    const QByteArray bytes = file.read(kMaxTextFileBytes);

    QStringDecoder decoder(QStringConverter::encodingForData(bytes).value_or(QStringConverter::Utf8));
    QString text = decoder(bytes);
    if (decoder.hasError()) {
        QStringDecoder system(QStringConverter::System);
        text = system(bytes);
    }
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QLatin1String("md") || suffix == QLatin1String("markdown")) {
        text = QString::fromStdString(utts::text::strip_markdown(text.toStdString()));
    }
    return text;
}

}  // namespace utts::reader
