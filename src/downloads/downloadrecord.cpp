#include "downloadrecord.h"
#include "files/fileidentity.h"
#include "files/filemetadata.h"
#include <QDateTime>
#include <QFile>
#include <QFileInfo>

namespace drop {
DownloadRecord DownloadRecord::saved(const Remote& remote,const QString& path)
{
    const QFileInfo info(path);
    DownloadRecord record{remote.file,remote.key(),fileIdentity(path).key(),info.lastModified().toMSecsSinceEpoch()};
    record.file.name = info.fileName();
    record.file.path = path;
    // A saved preview always opens locally, without a live publisher.
    record.file.id.clear();
    record.file.versioned = record.file.onDemand = false;
    return record;
}

DownloadRecord DownloadRecord::restore(const QJsonObject& data)
{
    DownloadRecord record;
    record.key = data["key"].toString();
    record.identity = data["identity"].toString();
    record.modified = data["modified"].toInteger(-1);
    auto& file = record.file;
    file.name = data["name"].toString();
    file.path = data["path"].toString();
    file.source = data["source"].toString();
    file.bytes = data["bytes"].toInteger();
    file.sha = data["sha"].toString();
    const QFileInfo info(file.path);
    if (info.size()!=file.bytes || info.lastModified().toMSecsSinceEpoch()!=record.modified ||
        fileIdentity(info.absoluteFilePath()).key()!=record.identity)
        record.localState = "checking";
    if (data["isNote"].toBool()) {
        QFile input(info.absoluteFilePath());
        if (input.open(QIODevice::ReadOnly)) file.note = noteExcerpt(input.read(noteLimit));
    }
    // Older versions did not persist all preview hints.
    file.textFile = data["textFile"].toBool(hasTextSuffix(file.name));
    file.imageFile = data["imageFile"].toBool(hasImageSuffix(file.name));
    file.imageNote = data["imageNote"].toBool();
    const bool media = !file.textFile && !file.imageFile;
    file.videoType = data["videoType"].toString(media ? videoTypeForName(file.name) : QString{});
    file.audioType = data["audioType"].toString(media && file.videoType.isEmpty() ? audioTypeForName(file.name) : QString{});
    file.pdfFile = data["pdfFile"].toBool(info.suffix().compare("pdf",Qt::CaseInsensitive)==0);
    return record;
}

QJsonObject DownloadRecord::settings() const
{
    // Explicit allowlist. Neither clipboard content nor UI state belongs in the INI.
    QJsonObject data{{"key",key},{"path",file.path},{"name",file.name},{"source",file.source},
        {"bytes",file.bytes},{"sha",file.sha},{"modified",modified},{"identity",identity},
        {"textFile",file.textFile},{"imageFile",file.imageFile},{"imageNote",file.imageNote},
        {"videoType",file.videoType},{"audioType",file.audioType},{"pdfFile",file.pdfFile}};
    if (!file.note.isEmpty()) data.insert("isNote",true);
    return data;
}

QVariantMap DownloadRecord::display() const
{
    auto fields = displayFile(file);
    fields.insert(QVariantMap{{"key",key},{"source",file.source},{"path",file.path},
        {"modified",modified},{"identity",identity},{"recordId",recordId},{"localState",localState},
        {"running",false}});
    return fields;
}
} // namespace drop
