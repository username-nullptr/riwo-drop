#include "httpclient.h"
#include <riwo/core/execution.h>
#include <riwo/http/client/client.h>
#include "pinnedconnector.h"
#include "platformnetwork.h"
#include <QPointer>
#include <QTemporaryFile>
#include <QTimer>
#include <thread>
#include <utility>
#include <vector>

namespace drop {
namespace {
namespace http = riwo::http;

// Keep at most one chunk queued for delivery per request. The consumer can
// cancel the reply or apply its bandwidth limit before the next read.
struct Job : std::enable_shared_from_this<Job> {
    QObject* dispatcher;
    QPointer<HttpReply> target;
    riwo::io_context_t& io;
    http::detail::client_state_ptr client;
    http::session_stream_ptr stream;
    QByteArray buffer, body;
    bool cancelled = false;

    Job(QObject* owner,HttpReply* reply,riwo::io_context_t& context)
        : dispatcher(owner),target(reply),io(context) {}
    void cancel() {
        cancelled = true;
        if (stream) stream->cancel();
    }
    void deliver(auto callback) {
        QMetaObject::invokeMethod(dispatcher,[target=target,callback=std::move(callback)] {
            if (target && !target->isFinished()) callback(*target);
        },Qt::QueuedConnection);
    }
    void fail(riwo::error_code error) {
        deliver([reason=QString::fromStdString(error.message()),timeout=error==asio::error::timed_out](HttpReply& reply) {
            reply.finish(timeout ? HttpReply::TimeoutError : HttpReply::NetworkError,reason);
        });
    }
    void read() {
        if (cancelled) return;
        buffer.resize(128*1024);
        stream->inbound_body()->read_some(riwo::buffer(buffer.data(),buffer.size()),
            [self=shared_from_this()](riwo::error_code error,auto read) {
                if (self->cancelled) return;
                if (error) return self->fail(error);
                self->buffer.resize(read.bytes);
                // The connection can already be serving another range at EOF.
                if (read.eof) self->stream.reset();
                self->deliver([weak=std::weak_ptr(self),block=std::move(self->buffer),eof=read.eof](HttpReply& reply) {
                    if (!block.isEmpty()) reply.append(block);
                    if (eof) reply.finish();
                    else if (auto job=weak.lock(); job && !reply.isFinished())
                        asio::post(job->io,[job]{ job->read(); });
                });
            });
    }
    void headers(int status,const http::fields& headers,http::method::well_known op) {
        QMap<QByteArray,QByteArray> fields;
        for (auto name : {"Content-Length","Content-Range","X-File-SHA256","Location","X-RateLimit-Remaining"})
            if (auto value = headers.find_first(name))
                fields.insert(name,QByteArray(value->data(),value->size()));
        const bool done = op!=http::method::get || status>=300;
        deliver([status,fields,done](HttpReply& reply) {
            reply.status = status;
            reply.headers = fields;
            if (done) reply.finish();
        });
        if (!done) {
            stream->inbound_body()->set_ready();
            read();
        }
    }
    void waitForHeaders(http::method::well_known op) {
        stream->wait_response([weak=weak_from_this(),op](riwo::error_code error,http::reply_head head) {
            auto self = weak.lock();
            if (!self || self->cancelled) return;
            if (error) return self->fail(error);
            self->headers(head.status.code(),head.headers,op);
        });
    }
    void writeBody(http::method::well_known op) {
        stream->outbound_body()->write(riwo::buffer(body.constData(),body.size()),
            [self=shared_from_this(),op](riwo::error_code error,size_t written) {
                if (self->cancelled) return;
                if (error) return self->fail(error);
                if (written!=size_t(self->body.size())) return self->fail(asio::error::message_size);
                self->stream->outbound_body()->finish({},[self,op](riwo::error_code error) {
                    if (self->cancelled) return;
                    if (error) return self->fail(error);
                    self->waitForHeaders(op);
                });
            });
    }
    void run(const HttpRequest& req,http::method::well_known op) {
        http::request request(op,req.url.toEncoded().toStdString());
        for (auto it=req.headers.cbegin(); it!=req.headers.cend(); ++it)
            request.headers().set(it.key().toStdString(),it.value().toStdString());
        request.headers().set("Accept-Encoding","identity");
        // The browser invitation endpoint requires a length even over HTTP/2.
        if (!body.isEmpty()) request.headers().set("Content-Length",std::to_string(body.size()));
        // Riwo's send() exposes the reply only after headers arrive. Use the
        // underlying stream so we can cancel that wait without cancelling the
        // entire pool or destroying a client_exchange after a successful read.
        const auto spec = body.isEmpty() ? http::body_spec::empty() : http::body_spec::known(body.size());
        client->open(request,spec,[weak=weak_from_this(),op](riwo::error_code error,http::session_stream_ptr active) {
            auto self = weak.lock();
            if (!self || self->cancelled) {
                if (active) active->cancel();
                return;
            }
            if (error) return self->fail(error);
            self->stream = std::move(active);
            if (self->body.isEmpty()) self->waitForHeaders(op);
            else self->writeBody(op);
        });
    }
};
} // namespace

HttpReply::~HttpReply()
{
    if (cancel) cancel();
}

QByteArray HttpReply::readAll()
{
    return std::exchange(buffer,{});
}

QByteArray HttpReply::read(qsizetype count)
{
    if (count>=buffer.size()) return readAll();
    const auto data = buffer.left(count);
    buffer.remove(0,count);
    return data;
}

void HttpReply::append(const QByteArray& data)
{
    if (complete) return;
    buffer.append(data);
    received += data.size();
    Q_EMIT readyRead();
    if (!complete) Q_EMIT downloadProgress(received,headers.value("Content-Length").toLongLong());
}

void HttpReply::finish(Error result,const QString& message)
{
    if (complete) return;
    if (cancel) std::exchange(cancel,{})();
    error = result;
    errorString = message;
    complete = true;
    Q_EMIT finished();
}

struct HttpClient::Impl {
    NetworkOptions options;
    riwo::io_context_t io;
    asio::executor_work_guard<riwo::io_executor_t> work{io.get_executor()};
    http::detail::client_state_ptr pool;
    std::vector<std::weak_ptr<http::transport_connector>> connectors;
    Proxy lastProxy;
    QByteArray lastPin;
    int lastTimeout = 0;
    bool lastUpdate = false;
    QTemporaryFile roots;
    std::thread worker;

    ~Impl() {
        if (!worker.joinable()) return;
        // Reply destruction queues per-exchange cancellation. Process those
        // operations before stopping the executor that owns the sockets.
        asio::post(io,[this]{
            for (auto& ref : connectors) if (auto connector=ref.lock()) connector->cancel();
            pool.reset();
            io.stop();
        });
        worker.join();
    }

    http::detail::client_state_ptr session(const Proxy& proxy,const QByteArray& pin,int timeout,bool update) {
        if (timeout<=0) timeout = 15000;
        if (pool && lastPin==pin && lastProxy==proxy && lastTimeout==timeout && lastUpdate==update) return pool;
        http::client_config config;
        config.cookies.enabled = false;
        config.auto_decompression = false;
        config.redirects.max_redirects = 0;
        config.retries.max_attempts = 1;
        config.timeout.connect = config.timeout.header = config.timeout.body_idle = std::chrono::milliseconds(timeout);
        config.proxy.use_environment = proxy.environment;
        if (!proxy.endpoint.isEmpty()) {
            config.proxy.forward_proxy = riwo::url(proxy.endpoint.toEncoded().toStdString());
            config.proxy.type = proxy.endpoint.scheme()=="socks5" ? http::proxy_type::socks5 : http::proxy_type::http;
        }
#ifdef Q_OS_WIN
        if (update) {
            if (!roots.isOpen()) exportSystemRoots(roots);
            config.tls.certificate_authority_file = roots.filesystemFileName();
        }
#endif
        http::detail::connector_ptr adapter;
        if (!pin.isEmpty()) {
            auto connector = pinnedConnector(io.get_executor(),pin);
            std::erase_if(connectors,[](const auto& ref){ return ref.expired(); });
            connectors.push_back(connector);
            adapter = http::detail::make_connector_adapter(io.get_executor(),std::move(connector));
        }
        pool = http::detail::make_client_state(io.get_executor(),config,{},std::move(adapter));
        lastPin = pin;
        lastProxy = proxy;
        lastTimeout = timeout;
        lastUpdate = update;
        return pool;
    }
};

HttpClient::HttpClient(const NetworkOptions& options,QObject* parent) : QObject(parent),impl(new Impl)
{
    impl->options = options;
}

HttpClient::~HttpClient()
{
    // Destroy the adapters while their cancellation executor is still valid.
    const auto owned = children();
    for (auto child : owned) if (auto reply=qobject_cast<HttpReply*>(child)) delete reply;
}

void HttpClient::configure(const NetworkOptions& options)
{
    impl->options = options;
}

HttpReply* HttpClient::get(const HttpRequest& request,const QByteArray& pin)
{
    return send(Method::Get,request,pin);
}
HttpReply* HttpClient::getUpdate(const HttpRequest& request)
{
    return send(Method::Get,request,{}, {},true);
}
HttpReply* HttpClient::head(const HttpRequest& request,const QByteArray& pin)
{
    return send(Method::Head,request,pin);
}
HttpReply* HttpClient::post(const HttpRequest& request,const QByteArray& pin,QByteArray body)
{
    return send(Method::Post,request,pin,std::move(body));
}

HttpReply* HttpClient::send(Method op,const HttpRequest& request,const QByteArray& pin,
                            QByteArray body,bool update)
{
    const auto url = request.url;
    const bool allowed = url.scheme()=="https" ? update || pin.size()==64 :
        !update && !impl->options.encryptedOnly && url.scheme()=="http" && pin.isEmpty();
    auto reply = new HttpReply(this);
    if (!allowed || !url.isValid() || !url.userInfo().isEmpty()) {
        QTimer::singleShot(0,reply,[reply] { reply->finish(HttpReply::NetworkError,"Invalid endpoint"); });
        return reply;
    }
    if (!impl->worker.joinable()) impl->worker = std::thread([p=impl.get()] { p->io.run(); });
    auto job = std::make_shared<Job>(this,reply,impl->io);
    job->body = std::move(body);
    reply->cancel = [job] {
        asio::post(job->io,[job] { job->cancel(); });
    };
    asio::post(impl->io,[p=impl.get(),job,request,options=impl->options,pin,op,update] {
        try {
            job->client = p->session(proxyFor(request.url,options),pin,request.timeout,update);
            const auto method = op==Method::Head ? http::method::head :
                                op==Method::Post ? http::method::post : http::method::get;
            job->run(request,method);
        } catch (const std::exception& error) {
            job->deliver([reason=QString::fromUtf8(error.what())](HttpReply& target) {
                target.finish(HttpReply::NetworkError,reason);
            });
        }
    });
    return reply;
}
} // namespace drop

