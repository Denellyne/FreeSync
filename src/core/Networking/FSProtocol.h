#pragma once
#include "../DiskObject/DiskFile.hpp"
#include "../Encrypt/Encrypt.h"
#include "FSDefines.hpp"
#include <chrono>
#include <coroutine>
#include <cstring>
#include <string>
#include <sys/socket.h>
#include <utility>

struct Request {
  enum OP : uint8_t { ADD, DELETE } type = ADD;
  explicit Request(const std::string_view filePath,
                   const std::string_view fsPath,
                   const bool isExecutable) noexcept
      : filePath(filePath), fsPath(fsPath), isExecutable(isExecutable) {}

  explicit Request(const std::string_view fsPath) noexcept
      : type(DELETE), fsPath(fsPath) {
    this->complete = true;
  }
  Request(const Request &) = delete;
  Request &operator=(const Request &) = delete;

  Request(Request &&) noexcept = default;
  Request &operator=(Request &&other) noexcept {
    std::swap(this->filePath, other.filePath);
    std::swap(this->fsPath, other.fsPath);
    std::swap(this->id, other.id);
    std::swap(this->complete, other.complete);
    std::swap(this->type, other.type);
    std::swap(this->file, other.file);
    return *this;
  }
  std::string filePath, fsPath, hash;
  int id = -1;
  bool complete = type == DELETE, isExecutable = false;
  DiskFile file = DiskFile(true);
  const int64_t timestamp =
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count();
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
  struct DetachedTask {
    struct promise_type {
      DetachedTask get_return_object() noexcept { return {}; }
      std::suspend_never initial_suspend() noexcept { return {}; }
      std::suspend_never final_suspend() noexcept { return {}; }
      void return_void() noexcept {}
      void unhandled_exception() noexcept {}
    };
  };
  template <typename T> struct Task {
    struct promise_type;
    using handle_type = std::coroutine_handle<promise_type>;

    struct promise_type {
      T _value{};
      std::coroutine_handle<> continuation = nullptr;

      Task get_return_object() noexcept {
        return Task(handle_type::from_promise(*this));
      }
      std::suspend_always initial_suspend() noexcept { return {}; }

      struct Final {
        bool await_ready() const noexcept { return false; }
        std::coroutine_handle<> await_suspend(handle_type h) noexcept {
          auto c = h.promise().continuation;
          return c ? c : std::noop_coroutine();
        }
        void await_resume() const noexcept {}
      };
      Final final_suspend() noexcept { return {}; }

      void return_value(T &&v) noexcept { _value = std::move(v); }
      void unhandled_exception() noexcept {}
    };

    struct Awaiter {
      handle_type h;
      bool await_ready() const noexcept { return !h || h.done(); }
      std::coroutine_handle<>
      await_suspend(std::coroutine_handle<> caller) noexcept {
        h.promise().continuation = caller;
        return h;
      }
      T await_resume() { return std::move(h.promise()._value); }
    };
    Awaiter operator co_await() noexcept { return Awaiter{handle}; }

    handle_type handle;
    explicit Task(handle_type h) noexcept : handle(h) {}
    Task(Task &&o) noexcept : handle(std::exchange(o.handle, nullptr)) {}
    Task(const Task &) = delete;
    ~Task() {
      if (handle)
        handle.destroy();
    }
  };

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
