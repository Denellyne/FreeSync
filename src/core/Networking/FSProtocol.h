#pragma once
#include "../DiskObject/DiskFile.hpp"
#include "../Encrypt/Encrypt.h"
#include "FSDefines.hpp"
#include <cstring>
#include <string>
#include <sys/socket.h>
#include <utility>

struct Request {
  explicit Request(const std::string_view fsPath, const bool isExecutable,
                   const uint32_t id) noexcept
      : fsPath(fsPath), id(id), isExecutable(isExecutable) {}

  explicit Request(const std::string_view fsPath) noexcept
      : fsPath(fsPath), type(DELETE) {
    this->complete = true;
  }
  Request(const Request &) = delete;
  Request &operator=(const Request &) = delete;

  Request(Request &&) noexcept = default;
  Request &operator=(Request &&other) noexcept {
    std::swap(this->fsPath, other.fsPath);
    std::swap(this->id, other.id);
    std::swap(this->complete, other.complete);
    std::swap(this->type, other.type);
    std::swap(this->file, other.file);
    return *this;
  }
  std::string fsPath, hash;
  uint32_t id = 0;
  enum OP : bool { ADD, DELETE } type = ADD;
  bool complete = type == DELETE, isExecutable = false;
  DiskFile file = DiskFile(true);
};
class FSProtocol {
public:
  virtual ~FSProtocol() = default;
  template <ByteSpan... Args>
  static SSLString generatePacket(const FSCode code,
                                  const Args... arg) noexcept {
    uint32_t size = COMMAND_LENGTH;
    for (const auto &vec : {arg...})
      size += vec.size();

    std::vector<unsigned char> packet(size);
    {
      const std::string command = FSCodeStr(code);
      memcpy(packet.data(), command.data(), COMMAND_LENGTH);
    }

    uint32_t idx = COMMAND_LENGTH;
    for (const auto &vec : {arg...}) {
      memcpy(packet.data() + idx, vec.data(), vec.size());
      idx += vec.size();
    }

    return SSLString(packet);
  }

protected:
  [[nodiscard]] bool writeToSocket(const int fd,
                                   const SSLString &message) noexcept;
  [[nodiscard]] bool writeToSocketAES(const int fd, const uint32_t id,
                                      const SSLString &data) noexcept;
  [[nodiscard]] static bool writePrimitive(const int fd, void *data,
                                           const uint32_t size) noexcept;
  [[nodiscard]] static bool readPacket(const int fd, void *data,
                                       uint32_t numBytes) noexcept;
  [[nodiscard]] static StringOpt readSocket(const int fd) noexcept;
  [[nodiscard]] StringOpt readSocketRSA(const int fd) noexcept;
  [[nodiscard]] StringOpt readSocketAES(const int fd) noexcept;

  AESPtr _aes = nullptr;
  RSAPtr _private = nullptr;
  RSAPtr _public = nullptr;

  bool _error = false;
};
