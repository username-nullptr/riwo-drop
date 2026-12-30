#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QImage>
#include <QProcess>
#include <QThread>
#include <QTimer>
#include <optional>

namespace drop {
namespace {
// Capture jobs use short-lived QThreads. Serialize complete requests on a
// dedicated thread so that the pipe and its idle timer have stable affinity.
class OcrClient {
    QThread thread;
    QProcess* process = new QProcess;
    QTimer* idle = new QTimer(process);

    void stop()
    {
        idle->stop();
        if (process->state()==QProcess::NotRunning) return;
        process->closeWriteChannel();
        if (!process->waitForFinished(500)) {
            process->kill();
            process->waitForFinished(1000);
        }
    }

    std::optional<QByteArray> request(const QImage& page, const QByteArray& models)
    {
        idle->stop();
        if (process->state()==QProcess::NotRunning) {
            const QDir dir(QCoreApplication::applicationDirPath()+"/ocr");
            process->setWorkingDirectory(dir.path());
            process->setStandardErrorFile(QProcess::nullDevice());
            process->start(dir.filePath("ocrworker.exe"),{});
            if (!process->waitForStarted(5000)) return std::nullopt;
        }
        const quint32 header[]{quint32(page.width()),quint32(page.height()),
                               quint32(page.bytesPerLine()),quint32(models.size())};
        if (process->write(reinterpret_cast<const char*>(header),sizeof(header))!=sizeof(header) ||
            process->write(models)!=models.size() ||
            process->write(reinterpret_cast<const char*>(page.constBits()),page.sizeInBytes())!=page.sizeInBytes())
            return std::nullopt;
        QDeadlineTimer deadline(30000);
        auto waitFor = [&](quint32 n) {
            while (process->bytesAvailable()<n)
                if (deadline.hasExpired() || !process->waitForReadyRead(int(deadline.remainingTime())))
                    return false;
            return true;
        };
        quint32 bytes;
        if (!waitFor(sizeof(bytes)) ||
            process->read(reinterpret_cast<char*>(&bytes),sizeof(bytes))!=sizeof(bytes) ||
            bytes>16*1024*1024 || !waitFor(bytes)) return std::nullopt;
        idle->start(60000);
        return process->read(bytes);
    }

public:
    OcrClient()
    {
        idle->setSingleShot(true);
        QObject::connect(idle,&QTimer::timeout,process,[this] { stop(); });
        process->moveToThread(&thread);
        QObject::connect(&thread,&QThread::finished,process,&QObject::deleteLater);
        thread.start();
    }
    ~OcrClient()
    {
        QMetaObject::invokeMethod(process,[this] { stop(); },Qt::BlockingQueuedConnection);
        thread.quit();
        thread.wait();
    }
    std::optional<QByteArray> read(const QImage& page, const QString& models)
    {
        std::optional<QByteArray> result;
        QMetaObject::invokeMethod(process,[&] {
            result = request(page,models.toLatin1());
            if (!result) stop();
        },Qt::BlockingQueuedConnection);
        return result;
    }
};
} // namespace

std::optional<QByteArray> cachedOcr(const QImage& page, const QString& models)
{
    if (page.sizeInBytes()>128*1024*1024) return std::nullopt;
    static OcrClient client;
    return client.read(page,models);
}
} // namespace drop
