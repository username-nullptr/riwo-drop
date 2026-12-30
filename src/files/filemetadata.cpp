#include "filemetadata.h"

namespace drop {
namespace {
QVariantMap contentFields(const Item& file)
{
    return {{"name",file.name},{"note",file.note},{"imageNote",file.imageNote},
            {"textFile",file.textFile},{"imageFile",file.imageFile},{"videoType",file.videoType},
            {"audioType",file.audioType},{"pdfFile",file.pdfFile}};
}
}

QJsonObject manifestFile(const Item& file)
{
    auto fields = QJsonObject::fromVariantMap(contentFields(file));
    fields.insert("id",file.id);
    fields.insert("size",file.bytes);
    fields.insert("sha256",file.sha);
    fields.insert("onDemand",file.onDemand);
    return fields;
}

QVariantMap displayFile(const Item& file)
{
    auto fields = contentFields(file);
    fields.insert("sha",file.sha);
    fields.insert("bytes",file.bytes);
    fields.insert("size",formatSize(file.bytes));
    fields.insert("completeNote",file.completeNote());
    return fields;
}
} // namespace drop
