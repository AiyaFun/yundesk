#include "clipsync/tls_transport.h"

#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <asio/connect.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/ip/v6_only.hpp>
#include <asio/post.hpp>
#include <asio/read.hpp>
#include <asio/ssl.hpp>
#include <asio/steady_timer.hpp>
#include <asio/write.hpp>
#include <atomic>
#include <charconv>
#include <deque>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

namespace crossdesk::clipsync {
namespace {
using Tcp = asio::ip::tcp;
using Error = asio::error_code;
constexpr unsigned char kAlpn[] = "\x0eyundesk-clip/1";
constexpr size_t kAlpnSize = sizeof(kAlpn) - 1;
constexpr size_t kMaxConnections = 64, kMaxUnproven = 16;
constexpr size_t kReadAhead = 8u << 20;
constexpr auto kConnectTime = std::chrono::seconds(8);
constexpr auto kCloseTime = std::chrono::seconds(3);

void Require(bool ok) {
  if (!ok) throw std::runtime_error("Cannot create a certificate for clipboard sync");
}
std::string Pem(BIO* bio) {
  char* data = nullptr;
  const auto size = BIO_get_mem_data(bio, &data);
  return {data, static_cast<size_t>(size)};
}
std::string KeyHash(X509* certificate) {
  if (!certificate) return {};
  unsigned char* der = nullptr;
  const int size = i2d_X509_PUBKEY(X509_get_X509_PUBKEY(certificate), &der);
  if (size <= 0) return {};
  auto hash = Sha256Hex({reinterpret_cast<char*>(der), static_cast<size_t>(size)});
  OPENSSL_free(der);
  return hash;
}
}  // namespace

Certificate Certificate::Create() {
  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
      EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "prime256v1"), EVP_PKEY_free);
  std::unique_ptr<X509, decltype(&X509_free)> cert(X509_new(), X509_free);
  Require(key && cert);
  X509_set_version(cert.get(), 2);
  ASN1_INTEGER_set(X509_get_serialNumber(cert.get()), 1);
  // The devices' clocks may be far apart, and the dates prove nothing here.
  X509_gmtime_adj(X509_getm_notBefore(cert.get()), -10L * 365 * 86400);
  X509_gmtime_adj(X509_getm_notAfter(cert.get()), 30L * 365 * 86400);
  X509_set_pubkey(cert.get(), key.get());
  auto* name = X509_get_subject_name(cert.get());
  X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
                             reinterpret_cast<const unsigned char*>("clip"), -1, -1, 0);
  X509_set_issuer_name(cert.get(), name);
  Require(X509_sign(cert.get(), key.get(), EVP_sha256()) > 0);
  Certificate result;
  std::unique_ptr<BIO, decltype(&BIO_free)> bio(BIO_new(BIO_s_mem()), BIO_free);
  Require(PEM_write_bio_PrivateKey(bio.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr) == 1);
  result.key_pem = Pem(bio.get());
  (void)BIO_reset(bio.get());
  Require(PEM_write_bio_X509(bio.get(), cert.get()) == 1);
  result.pem = Pem(bio.get());
  return result;
}

std::string FormatEndpoint(const std::string& address, unsigned port) {
  return (address.find(':') == std::string::npos ? address : "[" + address + "]") + ":" +
         std::to_string(port);
}
bool ParseEndpoint(const std::string& text, std::string& address, unsigned& port,
                   unsigned default_port) {
  port = default_port;
  std::string number;
  if (!text.empty() && text.front() == '[') {
    const auto end = text.find(']');
    if (end == std::string::npos) return false;
    address = text.substr(1, end - 1);
    if (end + 1 < text.size()) {
      if (text[end + 1] != ':') return false;
      number = text.substr(end + 2);
      if (number.empty()) return false;
    }
  } else if (const auto colon = text.find(':');
             colon != std::string::npos && text.find(':', colon + 1) == std::string::npos) {
    address = text.substr(0, colon);
    number = text.substr(colon + 1);
    if (number.empty()) return false;
  } else {
    address = text;
  }
  if (!number.empty()) {
    const auto [end, error] = std::from_chars(number.data(), number.data() + number.size(), port);
    if (error != std::errc{} || end != number.data() + number.size()) return false;
  }
  return !address.empty() && address.size() <= 253 && port > 0 && port <= 65535 &&
         address.find_first_of(" \t\r\n/") == std::string::npos;
}

struct TlsNetwork::Impl : std::enable_shared_from_this<Impl> {
  struct Connection;
  // What the hub sees. It outlives the connection.
  struct Handle : Transport {
    std::weak_ptr<Connection> connection;
    std::shared_ptr<std::atomic<size_t>> queued = std::make_shared<std::atomic<size_t>>(0);
    bool initiator = false;
    std::string binding, endpoint, tag;
    void Send(std::string frame) override;
    size_t Queued() const override { return *queued; }
    void Close() override;
    bool Initiator() const override { return initiator; }
    const std::string& Binding() const override { return binding; }
    std::string Endpoint() const override { return endpoint; }
  };
  struct Connection : std::enable_shared_from_this<Connection> {
    Connection(std::shared_ptr<Impl> owner, Tcp::socket socket, asio::ssl::context& context)
        : network(owner), stream(std::move(socket), context), timer(owner->io) {}
    std::weak_ptr<Impl> network;
    asio::ssl::stream<Tcp::socket> stream;
    asio::steady_timer timer;
    std::shared_ptr<Handle> handle;
    int id = 0;
    bool opened = false, started = false, closing = false, closed = false;
    bool writing = false, reading = false;
    std::deque<std::string> output;
    std::string batch;
    std::array<unsigned char, 4> prefix{};
    std::string input;
    size_t unread = 0;  // Delivered, not yet consumed.
  };
  using ConnectionPtr = std::shared_ptr<Connection>;

  Impl(const Certificate& certificate, Callbacks c)
      : callbacks(std::move(c)),
        server(asio::ssl::context::tls_server),
        client(asio::ssl::context::tls_client),
        work(asio::make_work_guard(io)) {
    for (auto* context : {&server, &client}) {
      SSL_CTX_set_min_proto_version(context->native_handle(), TLS1_3_VERSION);
      SSL_CTX_set_mode(context->native_handle(), SSL_MODE_RELEASE_BUFFERS);
      SSL_CTX_set_session_cache_mode(context->native_handle(), SSL_SESS_CACHE_OFF);
    }
    SSL_CTX_set_num_tickets(server.native_handle(), 0);
    server.use_certificate_chain(asio::buffer(certificate.pem));
    server.use_private_key(asio::buffer(certificate.key_pem), asio::ssl::context::pem);
    SSL_CTX_set_alpn_select_cb(
        server.native_handle(),
        [](SSL*, const unsigned char** out, unsigned char* out_size, const unsigned char* in,
           unsigned in_size, void*) {
          for (unsigned at = 0; at < in_size; at += in[at] + 1u)
            if (at + kAlpnSize <= in_size && !std::memcmp(in + at, kAlpn, kAlpnSize)) {
              *out = in + at + 1;
              *out_size = in[at];
              return SSL_TLSEXT_ERR_OK;
            }
          return SSL_TLSEXT_ERR_ALERT_FATAL;
        },
        nullptr);
    client.set_verify_mode(asio::ssl::verify_none);  // See Certificate.
    SSL_CTX_set_alpn_protos(client.native_handle(), kAlpn, kAlpnSize);
  }

  Callbacks callbacks;
  asio::io_context io{1};
  asio::ssl::context server, client;
  asio::executor_work_guard<asio::io_context::executor_type> work;
  std::thread thread;
  std::unique_ptr<Tcp::acceptor> acceptor;
  std::map<int, ConnectionPtr> connections;
  size_t unproven = 0;
  int next_id = 1;
  bool stopping = false;

  void Accept() {
    if (!acceptor || stopping) return;
    acceptor->async_accept([self = shared_from_this(), listening = acceptor.get()](
                               const Error& error, Tcp::socket socket) {
      if (self->stopping || self->acceptor.get() != listening) return;
      if (error == asio::error::operation_aborted) return;
      if (!error && self->connections.size() < kMaxConnections && self->unproven < kMaxUnproven)
        self->Secure(std::move(socket), self->server, asio::ssl::stream_base::server, {}, {});
      if (!error) return self->Accept();
      // Out of descriptors, for example. Do not spin.
      auto pause = std::make_shared<asio::steady_timer>(self->io, std::chrono::seconds(1));
      pause->async_wait([self, pause](const Error&) { self->Accept(); });
    });
  }

  void Secure(Tcp::socket socket, asio::ssl::context& context,
              asio::ssl::stream_base::handshake_type side, const std::string& endpoint,
              const std::string& tag) {
    Error ignored;
    socket.set_option(Tcp::no_delay(true), ignored);
    socket.set_option(asio::socket_base::keep_alive(true), ignored);
    auto c = std::make_shared<Connection>(shared_from_this(), std::move(socket), context);
    c->id = next_id++;
    c->handle = std::make_shared<Handle>();
    c->handle->connection = c;
    c->handle->initiator = side == asio::ssl::stream_base::client;
    c->handle->tag = tag;
    c->handle->endpoint = endpoint;
    connections[c->id] = c;
    ++unproven;
    c->timer.expires_after(kConnectTime);
    c->timer.async_wait([self = shared_from_this(), c](const Error& error) {
      if (!error) self->Finish(c);
    });
    c->stream.async_handshake(side, [self = shared_from_this(), c, side](const Error& error) {
      if (c->closed) return;
      auto* ssl = c->stream.native_handle();
      const unsigned char* protocol = nullptr;
      unsigned size = 0;
      SSL_get0_alpn_selected(ssl, &protocol, &size);
      // Both ends name the key of the end that listens.
      std::unique_ptr<X509, decltype(&X509_free)> peer(
          side == asio::ssl::stream_base::client ? SSL_get1_peer_certificate(ssl) : nullptr,
          X509_free);
      c->handle->binding = KeyHash(peer ? peer.get() : SSL_get_certificate(ssl));
      if (error || size + 1 != kAlpnSize || c->handle->binding.empty()) return self->Finish(c);
      c->timer.cancel();
      --self->unproven;
      c->opened = true;
      self->callbacks.opened(c->handle, c->id);
    });
  }

  void Read(const ConnectionPtr& c) {
    if (c->closed || c->closing || c->reading || !c->started || c->unread > kReadAhead) return;
    c->reading = true;
    asio::async_read(
        c->stream, asio::buffer(c->prefix), [self = shared_from_this(), c](const Error& error, size_t) {
          if (error || c->closed) return self->Finish(c);
          size_t size = 0;
          for (int i = 0; i < 4; ++i) size |= size_t(c->prefix[i]) << (8 * i);
          if (!size || size > kMaxFrame) return self->Finish(c);
          c->input.resize(size);
          asio::async_read(c->stream, asio::buffer(c->input),
                           [self, c, size](const Error& failed, size_t) {
                             if (failed || c->closed) return self->Finish(c);
                             c->reading = false;
                             c->unread += size;
                             self->callbacks.frame(c->id, std::move(c->input));
                             c->input = {};
                             self->Read(c);
                           });
        });
  }

  void Write(const ConnectionPtr& c) {
    if (c->closed || c->writing) return;
    if (c->output.empty()) {
      if (c->closing) Shutdown(c);
      return;
    }
    // Small frames go together in one record.
    c->batch.clear();
    size_t frames = 0;
    while (!c->output.empty() && (c->batch.empty() || c->batch.size() + c->output.front().size() < 65536)) {
      const auto& frame = c->output.front();
      for (int i = 0; i < 4; ++i) c->batch += static_cast<char>(frame.size() >> (8 * i));
      c->batch += frame;
      frames += frame.size();
      c->output.pop_front();
    }
    c->writing = true;
    asio::async_write(c->stream, asio::buffer(c->batch),
                      [self = shared_from_this(), c, frames](const Error& error, size_t) {
                        c->writing = false;
                        *c->handle->queued -= frames;
                        if (error || c->closed) return self->Finish(c);
                        if (self->callbacks.writable) self->callbacks.writable();
                        self->Write(c);
                      });
  }

  void Close(const ConnectionPtr& c) {
    if (c->closed || c->closing) return;
    c->closing = true;
    // What is queued still goes out, but the other end may be gone.
    c->timer.expires_after(kCloseTime);
    c->timer.async_wait([self = shared_from_this(), c](const Error& error) {
      if (!error) self->Finish(c);
    });
    Write(c);
  }
  void Shutdown(const ConnectionPtr& c) {
    c->writing = true;
    c->stream.async_shutdown([self = shared_from_this(), c](const Error&) { self->Finish(c); });
  }

  void Finish(const ConnectionPtr& c) {
    if (c->closed) return;
    c->closed = true;
    c->timer.cancel();
    Error ignored;
    c->stream.lowest_layer().shutdown(Tcp::socket::shutdown_both, ignored);
    c->stream.lowest_layer().close(ignored);
    connections.erase(c->id);
    if (c->opened) {
      callbacks.closed(c->id);
    } else {
      --unproven;
      if (c->handle->initiator && callbacks.dial_failed)
        callbacks.dial_failed(c->handle->endpoint, c->handle->tag);
    }
  }
};

void TlsNetwork::Impl::Handle::Send(std::string frame) {
  const auto c = connection.lock();
  const auto owner = c ? c->network.lock() : nullptr;
  if (!owner || frame.empty() || frame.size() > kMaxFrame) return;
  *queued += frame.size();
  asio::post(owner->io, [owner, c, frame = std::move(frame)]() mutable {
    if (c->closed || c->closing) {
      *c->handle->queued -= frame.size();
      return;
    }
    c->output.push_back(std::move(frame));
    owner->Write(c);
  });
}
void TlsNetwork::Impl::Handle::Close() {
  const auto c = connection.lock();
  const auto owner = c ? c->network.lock() : nullptr;
  if (owner) asio::post(owner->io, [owner, c] { owner->Close(c); });
}

TlsNetwork::TlsNetwork(Certificate certificate, Callbacks callbacks)
    : impl_(std::make_shared<Impl>(certificate, std::move(callbacks))) {
  impl_->thread = std::thread([impl = impl_.get()] { impl->io.run(); });
}
TlsNetwork::~TlsNetwork() {
  asio::post(impl_->io, [impl = impl_] {
    impl->stopping = true;
    Error ignored;
    if (impl->acceptor) impl->acceptor->close(ignored);
    // Goodbyes that are already queued get a moment to leave.
    std::vector<Impl::ConnectionPtr> open;
    for (const auto& [id, connection] : impl->connections) open.push_back(connection);
    for (const auto& connection : open)
      connection->opened ? impl->Close(connection) : impl->Finish(connection);
    impl->work.reset();
  });
  impl_->thread.join();
}

unsigned TlsNetwork::Listen(unsigned port) {
  const auto bind = [this](unsigned wanted) -> std::unique_ptr<Tcp::acceptor> {
    // One socket for IPv6 and IPv4, or IPv4 alone where IPv6 is switched off.
    for (const bool v6 : {true, false}) {
      Error error;
      auto acceptor = std::make_unique<Tcp::acceptor>(impl_->io);
      const auto protocol = v6 ? Tcp::v6() : Tcp::v4();
      acceptor->open(protocol, error);
      if (error) continue;
#ifndef _WIN32
      acceptor->set_option(asio::socket_base::reuse_address(true), error);
#endif
      if (v6) acceptor->set_option(asio::ip::v6_only(false), error);
      if (!error) acceptor->bind({protocol, static_cast<uint16_t>(wanted)}, error);
      if (!error) acceptor->listen(16, error);
      if (!error) return acceptor;
      if (error == asio::error::address_in_use) return nullptr;
    }
    return nullptr;
  };
  // Close to the usual port, so that it can still be found by address alone.
  std::unique_ptr<Tcp::acceptor> acceptor;
  for (unsigned next = port; port && next < port + kPorts && !acceptor; ++next) acceptor = bind(next);
  if (!acceptor) acceptor = bind(0);
  if (!acceptor) return 0;
  Error error;
  const auto actual = acceptor->local_endpoint(error).port();
  asio::post(impl_->io, [impl = impl_, taken = std::shared_ptr<Tcp::acceptor>(std::move(acceptor))] {
    impl->acceptor = std::make_unique<Tcp::acceptor>(std::move(*taken));
    impl->Accept();
  });
  return error ? 0 : actual;
}
void TlsNetwork::StopListening() {
  asio::post(impl_->io, [impl = impl_] { impl->acceptor.reset(); });
}

void TlsNetwork::Dial(const std::string& address, unsigned port, const std::string& tag) {
  asio::post(impl_->io, [impl = impl_, address, port, tag] {
    const auto endpoint = FormatEndpoint(address, port);
    if (impl->stopping || impl->connections.size() >= kMaxConnections) {
      if (impl->callbacks.dial_failed) impl->callbacks.dial_failed(endpoint, tag);
      return;
    }
    struct Attempt {
      explicit Attempt(asio::io_context& io) : resolver(io), socket(io), timer(io) {}
      Tcp::resolver resolver;
      Tcp::socket socket;
      asio::steady_timer timer;
      bool done = false;
    };
    auto attempt = std::make_shared<Attempt>(impl->io);
    const auto fail = [impl, attempt, endpoint, tag] {
      if (std::exchange(attempt->done, true)) return;
      attempt->resolver.cancel();
      Error ignored;
      attempt->socket.close(ignored);
      attempt->timer.cancel();
      if (impl->callbacks.dial_failed) impl->callbacks.dial_failed(endpoint, tag);
    };
    attempt->timer.expires_after(kConnectTime);
    attempt->timer.async_wait([fail](const Error& error) {
      if (!error) fail();
    });
    attempt->resolver.async_resolve(
        address, std::to_string(port),
        [impl, attempt, fail, endpoint, tag](const Error& error, const Tcp::resolver::results_type& found) {
          if (attempt->done) return;
          if (error) return fail();
          asio::async_connect(
              attempt->socket, found,
              [impl, attempt, fail, endpoint, tag](const Error& failed, const Tcp::endpoint&) {
                if (attempt->done) return;
                if (failed || impl->stopping) return fail();
                attempt->done = true;
                attempt->timer.cancel();
                impl->Secure(std::move(attempt->socket), impl->client,
                             asio::ssl::stream_base::client, endpoint, tag);
              });
        });
  });
}

void TlsNetwork::Start(int id) {
  asio::post(impl_->io, [impl = impl_, id] {
    const auto found = impl->connections.find(id);
    if (found == impl->connections.end()) return;
    found->second->started = true;
    impl->Read(found->second);
  });
}
void TlsNetwork::Consumed(int id, size_t bytes) {
  asio::post(impl_->io, [impl = impl_, id, bytes] {
    const auto found = impl->connections.find(id);
    if (found == impl->connections.end()) return;
    auto connection = found->second;
    connection->unread -= std::min(bytes, connection->unread);
    impl->Read(connection);
  });
}
const std::string& TlsNetwork::Tag(const Transport& transport) {
  return static_cast<const Impl::Handle&>(transport).tag;
}

}  // namespace crossdesk::clipsync
