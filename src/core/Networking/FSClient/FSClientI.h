#pragma once
#include "FSCommunicator/FSCommunicator.h"
#include <netinet/in.h>
#include <unistd.h>

class FSClientI {
public:
  FSClientI() = default;
  FSClientI &operator=(FSClientI &&other) noexcept {
    std::swap(this->_serverAddr, other._serverAddr);
    std::swap(this->_fd, other._fd);
    // std::swap(this->_private, other._private);
    // std::swap(this->_public, other._public);

    return *this;
  };
  ~FSClientI() noexcept {
    if (this->_fd != -1)
      close(this->_fd);
    this->_fd = -1;
  }

  FSCommunicator::Task<bool> connect() noexcept;
  FSCommunicator::Task<StringOpt>
  issueCommandRead(SSLString &&command) noexcept;
  FSCommunicator::Task<bool> issueNewCommand(SSLString &&command,
                                             uint32_t &id) noexcept;
  FSCommunicator::Task<bool> downloadFile(const std::string_view outPath,
                                          uint32_t id) noexcept;

  void disconnect() noexcept {
    if (this->_fd >= 0)
      close(this->_fd);
    this->_fd = -1;
  }

protected:
  int _fd = -1;
  struct sockaddr_in _serverAddr;
  // uint8_t _aesLifetime = 0;
  // bool invalidateAES() noexcept;
  void sendFile(const std::string &file, const std::string &fsPath,
                const uint64_t nodeId) const noexcept;
  FSCommunicator::Task<bool> checkConnection() noexcept;

  std::atomic_uint32_t _ids = 1;

private:
  FSCommunicator::Task<bool> finishDownload(DiskFile &&file,
                                            const std::string_view outPath,
                                            uint32_t id) noexcept;
  FSCommunicator::Task<bool> issueCommand(SSLString &&command,
                                          const uint32_t id) noexcept;
};
