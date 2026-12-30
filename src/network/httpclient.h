#pragma once
#include "network.h"
#include <QMap>
#include <QObject>
#include <QUrl>
#include <functional>
#include <memory>

namespace drop {
struct HttpRequest {
    QUrl url;
    int timeout = 15000;
    QMap<QByteArray,QByteArray> headers;
};

// A delivery queue on the caller's event loop. Riwo owns the HTTP session.
class HttpReply final : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    ~HttpReply() override;
    enum Error { NoError, NetworkError, TimeoutError, Cancelled };
    int status = 0;
    QMap<QByteArray,QByteArray> headers;
    Error error = NoError;
    QString errorString;
    bool isFinished() const { return complete; }
    qsizetype bytesAvailable() const { return buffer.size(); }
    QByteArray readAll();
    QByteArray read(qsizetype count);
    void append(const QByteArray& data);
    void finish(Error result = NoError,const QString& message = {});
    void abort() { finish(Cancelled,"Cancelled"); }
Q_SIGNALS:
    void readyRead();
    void finished();
    void downloadProgress(qint64 received,qint64 total);
private:
    friend class HttpClient;
    std::function<void()> cancel;
    QByteArray buffer;
    qint64 received = 0;
    bool complete = false;
};

class HttpClient : public QObject {
public:
    explicit HttpClient(const NetworkOptions& options = {}, QObject* parent = nullptr);
    ~HttpClient() override;
    void configure(const NetworkOptions& options);
    HttpReply* get(const HttpRequest&, const QByteArray& fingerprint);
    HttpReply* head(const HttpRequest&, const QByteArray& fingerprint);
    HttpReply* post(const HttpRequest&, const QByteArray& fingerprint, QByteArray body);
    virtual HttpReply* getUpdate(const HttpRequest&);
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    enum class Method { Get, Head, Post };
    HttpReply* send(Method, const HttpRequest&, const QByteArray&, QByteArray body = {}, bool update = false);
};
} // namespace drop
