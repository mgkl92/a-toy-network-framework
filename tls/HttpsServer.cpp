#include "HttpsServer.hpp"
#include "Buffer.hpp"
#include "EventLoop.hpp"
#include "HttpTransport.hpp"
#include "Logger.hpp"
#include "TcpConnection.hpp"
#include "TcpServer.hpp"

#include <openssl/err.h>
#include <openssl/ssl.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>

namespace mgkl {

namespace {

std::string sslErrorString() {
    const unsigned long code = ERR_get_error();

    if (code == 0) {
        return "no OpenSSL error";
    }

    char buf[256];
    ERR_error_string_n(code, buf, sizeof(buf));
    return buf;
}

// TcpConnection 之上的 TLS 服务端会话：memory BIO 承载 OpenSSL 密文，
// 明文经 Buffer 交给上层（HttpServer/Codec）。所有操作在连接 loop 线程。
class TlsConnection: public std::enable_shared_from_this<TlsConnection>, NonCopyable {
public:
    using PlaintextCallback = MessageCallback;

    TlsConnection(const TcpConnectionPtr & conn, SSL_CTX * ctx):
        conn_(conn), ssl_(SSL_new(ctx)), handshakeDone_(false), failed_(false), shutdownSent_(false) {
        if (!ssl_) {
            LOG_FATAL("TlsConnection: SSL_new failed: %s", sslErrorString().c_str());
        }

        BIO * rbio = BIO_new(BIO_s_mem());
        BIO * wbio = BIO_new(BIO_s_mem());

        if (!rbio || !wbio) {
            if (rbio) {
                BIO_free(rbio);
            }

            if (wbio) {
                BIO_free(wbio);
            }

            LOG_FATAL("TlsConnection: BIO_new failed: %s", sslErrorString().c_str());
        }

        BIO_set_mem_eof_return(rbio, -1);
        BIO_set_mem_eof_return(wbio, -1);
        SSL_set_bio(ssl_, rbio, wbio);  // SSL 接管两个 BIO 的所有权
        SSL_set_accept_state(ssl_);

        conn_->setMessageCallback([this](const TcpConnectionPtr &, Buffer * buf, Timestamp ts) {
            onRaw(buf, ts);
        });
    }

    ~TlsConnection() {
        if (conn_) {
            conn_->setMessageCallback(MessageCallback());
        }

        if (ssl_) {
            SSL_free(ssl_);
        }
    }

    void setPlaintextCallback(const PlaintextCallback & cb) {
        plaintextCallback_ = cb;
    }

    void send(const std::string & data) {
        if (failed_) {
            return;
        }

        if (!handshakeDone_) {
            pendingWrite_.append(data);
            return;
        }

        writePlaintext(data);
    }

    void shutdown() {
        if (failed_) {
            conn_->shutdown();
            return;
        }

        if (!shutdownSent_ && handshakeDone_) {
            ERR_clear_error();
            SSL_shutdown(ssl_);
            flushCiphertext();
            shutdownSent_ = true;
        }

        conn_->shutdown();
    }

private:
    void onRaw(Buffer * buf, Timestamp receiveTime) {
        auto self = shared_from_this();

        if (failed_) {
            buf->retrieveAll();
            return;
        }

        const std::string raw = buf->retrieveAllAsString();

        if (!raw.empty()) {
            BIO * rbio = SSL_get_rbio(ssl_);
            size_t offset = 0;

            while (offset < raw.size()) {
                const int chunk = static_cast<int>(
                    std::min<size_t>(raw.size() - offset, 16384));
                const int n = BIO_write(rbio, raw.data() + offset, chunk);

                if (n <= 0) {
                    fail("BIO_write");
                    return;
                }

                offset += static_cast<size_t>(n);
            }
        }

        pump(receiveTime);
    }

    void pump(Timestamp receiveTime) {
        if (failed_) {
            return;
        }

        if (!handshakeDone_) {
            ERR_clear_error();
            const int rc = SSL_do_handshake(ssl_);

            if (rc == 1) {
                handshakeDone_ = true;
                flushCiphertext();
            } else {
                const int err = SSL_get_error(ssl_, rc);
                flushCiphertext();

                if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
                    return;
                }

                fail("handshake");
                return;
            }
        }

        if (!pendingWrite_.empty()) {
            std::string pending;
            pending.swap(pendingWrite_);
            writePlaintext(pending);

            if (failed_) {
                return;
            }
        }

        const size_t before = plaintext_.readableBytes();
        char buf[16384];

        for (;;) {
            ERR_clear_error();
            const int n = SSL_read(ssl_, buf, sizeof(buf));

            if (n > 0) {
                plaintext_.append(buf, static_cast<size_t>(n));
                continue;
            }

            const int err = SSL_get_error(ssl_, n);

            if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
                break;
            }

            if (err == SSL_ERROR_ZERO_RETURN) {
                flushCiphertext();
                shutdown();
                return;
            }

            flushCiphertext();
            fail("SSL_read");
            return;
        }

        flushCiphertext();

        if (plaintext_.readableBytes() > before && plaintextCallback_) {
            plaintextCallback_(conn_, &plaintext_, receiveTime);
        }
    }

    void writePlaintext(const std::string & data) {
        if (failed_) {
            return;
        }

        if (!handshakeDone_) {
            pendingWrite_.append(data);
            return;
        }

        size_t offset = 0;

        while (offset < data.size()) {
            ERR_clear_error();
            const int chunk = static_cast<int>(std::min<size_t>(data.size() - offset, 16384));
            const int n = SSL_write(ssl_, data.data() + offset, chunk);

            if (n > 0) {
                offset += static_cast<size_t>(n);
                continue;
            }

            const int err = SSL_get_error(ssl_, n);

            if (err == SSL_ERROR_WANT_WRITE) {
                flushCiphertext();
                continue;
            }

            if (err == SSL_ERROR_WANT_READ) {
                pendingWrite_.append(data.data() + offset, data.size() - offset);
                return;
            }

            fail("SSL_write");
            return;
        }

        flushCiphertext();
    }

    void flushCiphertext() {
        BIO * wbio = SSL_get_wbio(ssl_);
        char buf[16384];

        for (;;) {
            const int n = BIO_read(wbio, buf, sizeof(buf));

            if (n <= 0) {
                break;
            }

            conn_->send(std::string(buf, static_cast<size_t>(n)));
        }
    }

    void fail(const char * where) {
        if (failed_) {
            return;
        }

        failed_ = true;
        LOG_ERROR("TlsConnection[%s]: %s failed: %s", conn_->name().c_str(), where,
                  sslErrorString().c_str());
        conn_->forceClose();
    }

    TcpConnectionPtr conn_;
    SSL * ssl_;
    Buffer plaintext_;
    PlaintextCallback plaintextCallback_;
    std::string pendingWrite_;
    bool handshakeDone_;
    bool failed_;
    bool shutdownSent_;
};

class TlsServerTransport: public HttpTransport {
public:
    TlsServerTransport(EventLoop * loop,
                       const AnyAddress & listenAddr,
                       std::string name,
                       std::shared_ptr<TlsContext> ctx):
        ctx_(std::move(ctx)), server_(loop, listenAddr, std::move(name)) {
        if (!ctx_) {
            LOG_FATAL("TlsServerTransport: null TlsContext");
        }

        server_.setConnectionCallback([this](const TcpConnectionPtr & conn) {
            onRawConnection(conn);
        });
        server_.setMessageCallback(MessageCallback());
    }

    ~TlsServerTransport() override {
        server_.setConnectionCallback(ConnectionCallback());
        server_.setMessageCallback(MessageCallback());
    }

    void setConnectionCallback(const ConnectionCallback & cb) override {
        connectionCallback_ = cb;
    }

    void setMessageCallback(const MessageCallback & cb) override {
        messageCallback_ = cb;
    }

    void setThreadNum(int numThreads) override {
        server_.setThreadNum(numThreads);
    }

    void start() override {
        server_.start();
    }

    AnyAddress listenAddress() const override {
        return server_.listenAddress();
    }

    void send(const TcpConnectionPtr & conn, const std::string & data) override {
        std::shared_ptr<TlsConnection> session = findSession(conn);

        if (session) {
            session->send(data);
        }
    }

    void shutdown(const TcpConnectionPtr & conn) override {
        std::shared_ptr<TlsConnection> session = findSession(conn);

        if (session) {
            session->shutdown();
        } else {
            conn->shutdown();
        }
    }

    void forceClose(const TcpConnectionPtr & conn) override {
        conn->forceClose();
    }

private:
    void onRawConnection(const TcpConnectionPtr & conn) {
        if (conn->connected()) {
            auto session = std::make_shared<TlsConnection>(conn, ctx_->nativeHandle());
            session->setPlaintextCallback([this](const TcpConnectionPtr & c, Buffer * buf,
                                                  Timestamp receiveTime) {
                if (messageCallback_) {
                    messageCallback_(c, buf, receiveTime);
                }
            });

            {
                std::lock_guard<std::mutex> lock(mutex_);
                sessions_[conn.get()] = session;
            }

            if (connectionCallback_) {
                connectionCallback_(conn);
            }
        } else {
            std::shared_ptr<TlsConnection> session;

            {
                std::lock_guard<std::mutex> lock(mutex_);
                const auto it = sessions_.find(conn.get());

                if (it != sessions_.end()) {
                    session = it->second;
                    sessions_.erase(it);
                }
            }

            if (connectionCallback_) {
                connectionCallback_(conn);
            }
        }
    }

    std::shared_ptr<TlsConnection> findSession(const TcpConnectionPtr & conn) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = sessions_.find(conn.get());
        return it == sessions_.end() ? std::shared_ptr<TlsConnection>() : it->second;
    }

    std::shared_ptr<TlsContext> ctx_;
    ConnectionCallback connectionCallback_;
    MessageCallback messageCallback_;
    std::mutex mutex_;
    std::unordered_map<const TcpConnection *, std::shared_ptr<TlsConnection>> sessions_;
    TcpServer server_;
};

std::unique_ptr<HttpTransport> makeTlsTransport(EventLoop * loop,
                                                const AnyAddress & listenAddr,
                                                std::string name,
                                                std::shared_ptr<TlsContext> context) {
    return std::unique_ptr<HttpTransport>(
        new TlsServerTransport(loop, listenAddr, std::move(name), std::move(context)));
}

}  // namespace

HttpsServer::HttpsServer(EventLoop * loop,
                         const AnyAddress & listenAddr,
                         std::string name,
                         std::shared_ptr<TlsContext> context):
    HttpServer(loop, makeTlsTransport(loop, listenAddr, std::move(name), std::move(context))) {}

}  // namespace mgkl
