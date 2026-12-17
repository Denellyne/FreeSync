#pragma once
#include "../FSProtocol.h"
#include "../ThreadPool/ThreadPool.hpp"
#include "FSCommunicator/FSCommunicator.h"
#include <atomic>
#include <cmath>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <print>
#include <unistd.h>

class FSServer {
public:
  FSServer() = delete;
  explicit FSServer(std::atomic_bool &running) noexcept;
  ~FSServer() noexcept {
    std::println("Closing server...");
    if (this->_serverFD != -1)
      close(this->_serverFD);
    this->_serverFD = -1;
  }
  void run() noexcept;
  static void handleConnection(const int fd,
                               const std::atomic_bool &running) noexcept;

  operator bool() const noexcept { return !this->_error; }

private:
  class Connection {
  public:
    Connection() = delete;
    Connection(const int fd) noexcept;
    ~Connection() noexcept {
      // if (this->_requestId > 0)
      // const bool _ = this->_manager.removeDeadConnection(this->_requestId);
      std::println("Closing connection of sock:{}", this->_fd);
      close(this->_fd);
    }
    void setBusy(const bool val = true) noexcept { this->_busy.store(val); }
    void shutdown() noexcept { this->_error.store(true); }
    [[nodiscard]] bool isBusy() const noexcept { return this->_busy.load(); }
    static FSCommunicator::DetachedTask
    run(std::shared_ptr<Connection> self) noexcept;
    [[nodiscard]] int getFd() const noexcept { return this->_fd; }
    [[nodiscard]] constexpr operator bool() const noexcept {
      return !this->_error.load();
    }
    [[nodiscard]] constexpr bool error() const noexcept {
      return this->_error.load();
    }

  private:
    [[nodiscard]] static std::string
    prettyFileSize(const size_t size) noexcept {
      int o{};
      double mantissa = static_cast<double>(size);
      for (; mantissa >= 1024.; mantissa /= 1024., ++o)
        ;
      return std::to_string(std::ceil(mantissa * 10.) / 10.) + "BKMGTPE"[o];
    }

    FSCommunicator::Task<bool> interpretCommand(const SSLString &command,
                                                const uint32_t id) noexcept;
    bool changeTimeout() {
      struct timeval timeout;
      timeout.tv_sec = 60 * 3;
      timeout.tv_usec = 0;
      if (setsockopt(this->_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout,
                     sizeof(timeout)) != 0) [[unlikely]] {
        std::println("Unable to update timeout value");
        return false;
      }
      if (setsockopt(this->_fd, SOL_SOCKET, SO_SNDTIMEO, &timeout,
                     sizeof(timeout)) != 0) [[unlikely]] {
        std::println("Unable to update timeout value");
        return false;
      }

      int idle = 120;
      int intvl = 30;
      int cnt = 5;

      if (setsockopt(this->_fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle,
                     sizeof(idle)) != 0) [[unlikely]] {
        this->_error = true;
        std::println("Unable to update timeout value");
        return false;
      }
      if (setsockopt(this->_fd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl,
                     sizeof(intvl)) != 0) [[unlikely]] {
        this->_error = true;
        std::println("Unable to update timeout value");
        return false;
      }
      if (setsockopt(this->_fd, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt)) !=
          0) [[unlikely]] {
        this->_error = true;
        std::println("Unable to update timeout value");
        return false;
      }
      return true;
    }

    int _fd = -1;
    std::atomic_bool _error = false;
    std::atomic_bool _busy = false;
    uint64_t _requestId = 0;
  };
  ThreadPool &_pool = ThreadPool::getPool();
  std::atomic_bool &_running;
  int _serverFD = -1;
  struct sockaddr_in _sockAddr;
  bool _error = false;
};
