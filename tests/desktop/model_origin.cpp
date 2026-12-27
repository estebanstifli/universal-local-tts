// A web server on this machine that offers one small file as if it were a model, for the tests
// of downloading from the application's windows. Nothing here reaches the network.

#include <httplib.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

#include "support.h"

namespace desktoptest {

struct ModelOrigin::Impl {
    httplib::Server server;
    std::thread thread;
    int port = 0;
    std::string body;
    std::atomic<bool> held{false};
    std::atomic<bool> failing{false};
    std::mutex mutex;
    QStringList ranges;
};

ModelOrigin::ModelOrigin() : impl_(std::make_unique<Impl>()) {
    impl_->body.resize(600'000);
    uint32_t value = 2026;
    for (char & byte : impl_->body) {
        value = value * 1664525u + 1013904223u;
        byte = static_cast<char>(value >> 24);
    }
    Impl * const impl = impl_.get();
    impl->server.Get("/org/tiny/resolve/r1/tiny.bin", [impl](const httplib::Request & request, httplib::Response & response) {
        {
            std::lock_guard lock(impl->mutex);
            impl->ranges.append(QString::fromStdString(request.get_header_value("Range")));
        }
        if (impl->failing.load()) {
            response.status = 404;
            return;
        }
        response.set_content_provider(impl->body.size(), "application/octet-stream",
                                      [impl](size_t offset, size_t length, httplib::DataSink & sink) {
                                          // Past the first third the transfer waits while it is held, until it is
                                          // let go or the client hangs up.
                                          while (impl->held.load() && offset >= kHeldAt) {
                                              if (!sink.is_writable()) return false;
                                              std::this_thread::sleep_for(std::chrono::milliseconds(10));
                                          }
                                          const size_t count = std::min<size_t>(length, 16 * 1024);
                                          return sink.write(impl->body.data() + offset, count);
                                      });
    });
    impl->port = impl->server.bind_to_any_port("127.0.0.1");
    impl->thread = std::thread([impl] { impl->server.listen_after_bind(); });
    impl->server.wait_until_ready();
}

ModelOrigin::~ModelOrigin() {
    impl_->held = false;
    impl_->server.stop();
    impl_->thread.join();
}

QString ModelOrigin::base() const { return QStringLiteral("http://127.0.0.1:%1").arg(impl_->port); }

QByteArray ModelOrigin::body() const { return QByteArray::fromStdString(impl_->body); }

void ModelOrigin::hold(bool held) { impl_->held = held; }

void ModelOrigin::fail(bool failing) { impl_->failing = failing; }

QStringList ModelOrigin::ranges() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->ranges;
}

}  // namespace desktoptest
