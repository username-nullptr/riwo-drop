#include "pinnedconnector.h"
#include <riwo/core/execution.h>
#include <openssl/x509v3.h>
#include <algorithm>
#include <array>
#include <utility>

namespace drop {
namespace {
namespace http = riwo::http;
using asio::ip::tcp;
using Socket = asio::ssl::stream<tcp::socket>;
using riwo::awaitable;
using riwo::use_awaitable;

// Riwo's stock connector accepts a CA file. LAN shares instead advertise a
// per-session SHA-256 leaf fingerprint. Verify it during the handshake, before
// sending the request path, including on connections acquired for a HEAD.
struct TlsStream {
    using executor_type = asio::any_io_executor;
    std::shared_ptr<Socket> socket;
    executor_type get_executor() const { return socket->get_executor(); }
    bool is_open() const noexcept { return socket->next_layer().is_open(); }
    http::transport_capabilities capabilities() const noexcept { return {.secure=true}; }
    void cancel() noexcept {
        riwo::error_code ignored;
        socket->next_layer().close(ignored);
    }
    void close(http::byte_stream::close_handler_t done) {
        cancel();
        asio::post(get_executor(),[done=std::move(done)]() mutable { std::move(done)(riwo::error_code{}); });
    }
    void read_some(riwo::mutable_buffer data,http::byte_stream::io_handler_t done) {
        socket->async_read_some(data,[keep=socket,done=std::move(done)](riwo::error_code error,size_t n) mutable {
            std::move(done)(error,n);
        });
    }
    void write(riwo::const_buffer data,http::byte_stream::io_handler_t done) {
        asio::async_write(*socket,data,[keep=socket,done=std::move(done)](riwo::error_code error,size_t n) mutable {
            std::move(done)(error,n);
        });
    }
};

// Riwo has already selected the route (including NO_PROXY and credentials).
// Only negotiate the tunnel here. The destination is always the advertised
// IPv4 literal, and no request path is sent until TLS verifies its identity.
awaitable<void> httpTunnel(tcp::socket& socket,const http::connect_request& request)
{
    const auto authority = request.host+":"+std::to_string(request.port);
    std::string message = "CONNECT "+authority+" HTTP/1.1\r\nHost: "+authority+"\r\n";
    if (const auto& auth = request.proxy.authorization) {
        if (auth->find_first_of("\r\n")!=std::string::npos) throw std::runtime_error("Invalid proxy credentials");
        message += "Proxy-Authorization: "+*auth+"\r\n";
    }
    message += "\r\n";
    co_await asio::async_write(socket,riwo::buffer(message),use_awaitable);
    std::string response;
    const auto n = co_await asio::async_read_until(socket,asio::dynamic_buffer(response,16384),"\r\n\r\n",use_awaitable);
    if (n!=response.size() || n<16 ||
        (!response.starts_with("HTTP/1.1 2") && !response.starts_with("HTTP/1.0 2")) ||
        response[10]<'0' || response[10]>'9' || response[11]<'0' || response[11]>'9' ||
        (response[12]!=' ' && response[12]!='\r'))
        throw std::runtime_error("HTTP CONNECT refused");
}

awaitable<void> socksTunnel(tcp::socket& socket,const http::proxy_policy& proxy,tcp::endpoint target)
{
    const bool auth = proxy.username.has_value();
    std::array<unsigned char,257> reply{};
    const std::array<unsigned char,3> greeting{5,1,static_cast<unsigned char>(auth ? 2 : 0)};
    co_await asio::async_write(socket,asio::buffer(greeting),use_awaitable);
    co_await asio::async_read(socket,asio::buffer(reply.data(),2),use_awaitable);
    if (reply[0]!=5 || reply[1]!=greeting[2]) throw std::runtime_error("SOCKS5 method refused");
    if (auth) {
        const auto& user = *proxy.username;
        const auto password = proxy.password.value_or(std::string{});
        if (user.empty() || user.size()>255 || password.empty() || password.size()>255)
            throw std::runtime_error("Invalid SOCKS5 credentials");
        std::string credentials{char(1),char(user.size())};
        credentials += user+char(password.size())+password;
        co_await asio::async_write(socket,riwo::buffer(credentials),use_awaitable);
        co_await asio::async_read(socket,asio::buffer(reply.data(),2),use_awaitable);
        if (reply[0]!=1 || reply[1]!=0) throw std::runtime_error("SOCKS5 authentication failed");
    }
    const auto ip = target.address().to_v4().to_bytes();
    const std::array<unsigned char,10> connect{5,1,0,1,ip[0],ip[1],ip[2],ip[3],
        static_cast<unsigned char>(target.port()>>8),static_cast<unsigned char>(target.port())};
    co_await asio::async_write(socket,asio::buffer(connect),use_awaitable);
    co_await asio::async_read(socket,asio::buffer(reply.data(),4),use_awaitable);
    if (reply[0]!=5 || reply[1]!=0 || reply[2]!=0) throw std::runtime_error("SOCKS5 connection refused");
    // Consume the entire bound address and port before starting TLS.
    size_t length = 0;
    if (reply[3]==1) length = 4;
    else if (reply[3]==4) length = 16;
    else if (reply[3]==3) {
        co_await asio::async_read(socket,asio::buffer(reply.data(),1),use_awaitable);
        length = reply[0];
    }
    if (!length) throw std::runtime_error("Invalid SOCKS5 address");
    co_await asio::async_read(socket,asio::buffer(reply.data(),length+2),use_awaitable);
}

struct Attempt {
    std::shared_ptr<Socket> socket;
    tcp::resolver resolver;
    asio::steady_timer deadline;
    riwo::error_code stopped;

    Attempt(asio::any_io_executor executor,asio::ssl::context& context,std::chrono::milliseconds timeout)
        : socket(std::make_shared<Socket>(executor,context)),resolver(executor),deadline(executor,timeout) {}

    void stop(riwo::error_code reason) {
        stopped = reason;
        resolver.cancel();
        TlsStream{socket}.cancel();
    }

    awaitable<void> establish(http::connect_request request,tcp::endpoint target) {
        if (stopped) co_return;
        auto& tcp = socket->next_layer();
        if (const auto& proxy = request.proxy.forward_proxy) {
            const auto scheme = proxy->protocol();
            const bool socks = scheme=="socks5" || scheme=="socks5h";
            if (!proxy->is_valid() || proxy->host().empty() || (!socks && scheme!="http"))
                throw std::runtime_error("Unsupported proxy");
            const auto port = proxy->port() ? proxy->port() : (socks ? 1080 : 80);
            const auto endpoints = co_await resolver.async_resolve(std::string(proxy->host()),std::to_string(port),use_awaitable);
            if (stopped) co_return;
            co_await asio::async_connect(tcp,endpoints,use_awaitable);
            if (stopped) co_return;
            if (socks) co_await socksTunnel(tcp,request.proxy,target);
            else co_await httpTunnel(tcp,request);
        } else {
            co_await tcp.async_connect(target,use_awaitable);
        }
        if (!stopped) co_await socket->async_handshake(asio::ssl::stream_base::client,use_awaitable);
    }
};

class PinnedConnector final : public http::transport_connector {
    executor_type executor;
    QByteArray fingerprint;
    asio::ssl::context context{asio::ssl::context::tls_client};
    std::vector<std::weak_ptr<Attempt>> pending;
    std::vector<std::weak_ptr<Socket>> sockets;
public:
    PinnedConnector(executor_type executor, QByteArray pin) : executor(executor),fingerprint(std::move(pin)) {
        context.set_verify_mode(asio::ssl::verify_peer);
        if (SSL_CTX_set_min_proto_version(context.native_handle(),TLS1_2_VERSION)!=1)
            throw std::runtime_error("TLS configuration failed");
    }
    executor_type get_executor() const noexcept override { return executor; }
    void cancel() noexcept override {
        for (auto& ref : pending) if (auto attempt=ref.lock()) attempt->stop(asio::error::operation_aborted);
        for (auto& ref : sockets) if (auto socket=ref.lock()) TlsStream{socket}.cancel();
    }
    void connect(http::connect_request request, connect_handler_t done) override {
        riwo::error_code error;
        const auto address = asio::ip::make_address_v4(request.host,error);
        if (error || request.scheme!="https") {
            std::move(done)(asio::error::operation_not_supported,result_t{});
            return;
        }
        auto attempt = std::make_shared<Attempt>(executor,context,request.deadline);
        const auto& socket = attempt->socket;
        std::erase_if(pending,[](const auto& weak) { return weak.expired(); });
        pending.push_back(attempt);
        std::erase_if(sockets,[](const auto& weak) { return weak.expired(); });
        sockets.push_back(socket);
        socket->set_verify_callback([pin=fingerprint,host=request.host](bool valid,asio::ssl::verify_context& verify) {
            auto store = verify.native_handle();
            auto leaf = X509_STORE_CTX_get_current_cert(store);
            if (!leaf || X509_STORE_CTX_get_error_depth(store)!=0 ||
                (!valid && X509_STORE_CTX_get_error(store)!=X509_V_ERR_DEPTH_ZERO_SELF_SIGNED_CERT)) return false;
            unsigned char digest[EVP_MAX_MD_SIZE];
            unsigned length = 0;
            return X509_check_ip_asc(leaf,host.c_str(),0)==1 &&
                X509_cmp_current_time(X509_get0_notBefore(leaf))<0 && X509_cmp_current_time(X509_get0_notAfter(leaf))>0 &&
                X509_digest(leaf,EVP_sha256(),digest,&length)==1 &&
                QByteArray(reinterpret_cast<const char*>(digest),length).toHex()==pin;
        });
        const std::string_view protocols = request.protocols.requirement==http::protocol_requirement::v1
            ? "\x08http/1.1" : "\x02h2\x08http/1.1";
        if (SSL_set_alpn_protos(socket->native_handle(),
            reinterpret_cast<const unsigned char*>(protocols.data()),unsigned(protocols.size()))!=0) {
            std::move(done)(asio::error::invalid_argument,result_t{});
            return;
        }
        attempt->deadline.async_wait([weak=std::weak_ptr(attempt)](riwo::error_code error) {
            if (auto pending=weak.lock(); !error && pending) pending->stop(asio::error::timed_out);
        });
        const tcp::endpoint target(address,request.port);
        asio::co_spawn(executor,attempt->establish(std::move(request),target),
            [attempt,done=std::move(done)](std::exception_ptr exception) mutable {
                attempt->deadline.cancel();
                if (attempt->stopped) return std::move(done)(attempt->stopped,result_t{});
                if (exception) {
                    try { std::rethrow_exception(exception); }
                    catch (const std::system_error& e) { return std::move(done)(e.code(),result_t{}); }
                    catch (...) { return std::move(done)(asio::error::connection_refused,result_t{}); }
                }
                const auto& socket = attempt->socket;
                result_t result;
                result.stream = http::make_byte_stream(TlsStream{socket});
                result.metadata.tls = true;
                const unsigned char* alpn = nullptr;
                unsigned length = 0;
                SSL_get0_alpn_selected(socket->native_handle(),&alpn,&length);
                if (length) result.metadata.alpn = std::string(reinterpret_cast<const char*>(alpn),length);
                if (result.metadata.alpn=="h2") result.selected_protocol = http::protocol::v2;
                std::move(done)(riwo::error_code{},std::move(result));
            });
    }
};
} // namespace

std::shared_ptr<http::transport_connector> pinnedConnector(asio::any_io_executor executor,QByteArray pin)
{
    return std::make_shared<PinnedConnector>(executor,std::move(pin));
}
} // namespace drop
