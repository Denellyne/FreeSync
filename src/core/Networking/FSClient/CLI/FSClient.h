#pragma once
#include "../../ThreadPool/ThreadPool.hpp"
#include "../FSClientI.h"
#include <expected>
#include <netinet/in.h>
#include <unistd.h>

class FSClient final : public FSClientI {
public:
  FSClient(const std::string_view ip) noexcept;
  FSClient &operator=(FSClient &&other) {
    std::swap(this->_serverAddr, other._serverAddr);
    std::swap(this->_fd, other._fd);

    return *this;
  };
  ~FSClient() noexcept {
    if (this->_fd != -1)
      close(this->_fd);
    this->_fd = -1;
  }
  FSCommunicator::DetachedTask run() noexcept;

  std::expected<bool, std::string> static validateCommand(
      const SSLString &command) noexcept;

  static const std::string &getIp(const std::string_view ip = "") noexcept {
    static bool initialized = false;
    static std::string IP;
    if (!initialized) {
      IP = ip;

      initialized = true;
    }
    return IP;
  }

  FSCommunicator::Task<bool> processCommand(SSLString &&command) noexcept;

private:
  FSCommunicator::Task<bool>
  handleSendFile(const std::span<const unsigned char> dataView) noexcept;
  ThreadPool &_pool = ThreadPool::getPool();
  FSCommunicator::DetachedTask sendFile(std::string file,
                                        const uint32_t id) noexcept;
};
