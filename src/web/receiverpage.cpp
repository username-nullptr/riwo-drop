#include "receiverpage.h"
#include <QFile>

namespace drop {
QStringList receiverFiles()
{
    return {"receive.html","structured-preview.js","browser-share.js","browser-formats.js",
            "browser-preview.js","browser-download.js","browser-selection.js","browser-upload.js"};
}

QByteArray receiverPage()
{
    // Cache only the static template. Each request gets its own QR and palette.
    static const auto contents = []() -> QByteArray {
        QByteArray html;
        for (const auto& name : receiverFiles()) {
            QFile file(":/web/"+name);
            if (!file.open(QIODevice::ReadOnly)) return {};
            if (name=="receive.html") {
                html = file.readAll();
                continue;
            }
            const auto marker = "/*"+name.chopped(3).toLatin1()+"*/";
            if (!html.contains(marker)) return {};
            html.replace(marker,file.readAll());
        }
        QFile hash(":/vendor/sha256.umd.min.js"), license(":/licenses/hash-wasm.txt");
        QFile marked(":/vendor/marked.umd.js"), markedLicense(":/licenses/marked.txt");
        if (!hash.open(QIODevice::ReadOnly) || !license.open(QIODevice::ReadOnly) ||
            !marked.open(QIODevice::ReadOnly) || !markedLicense.open(QIODevice::ReadOnly)) return {};
        html.replace("/*sha256*/","// "+license.readAll().replace("\n","\n// ")+"\n"+hash.readAll());
        html.replace("/*marked*/","// "+markedLicense.readAll().replace("\n","\n// ")+"\n"+marked.readAll());
        return html;
    }();
    return contents;
}
} // namespace drop
