#pragma once
#include "../../../FSQueue/FSQueue.hpp"
#include "../../IFSCommunicator.h"
#include <coroutine>
#include <mutex>
#include <unordered_map>

class FSCommunicator final : public IFSCommunicator {
public:
  ~FSCommunicator() noexcept override = default;
  static FSCommunicator &getCommunicator() noexcept {
    static FSCommunicator comm{};
    return comm;
  }
  [[nodiscard]] bool init(const int fd) noexcept override;

  Task<bool> sendErrorMessage(const int fd, const uint32_t id,
                              const std::string_view err) noexcept {
    co_return co_await writeSocket(
        fd, id, SSLString(FSCodeStr(ERR) + ' ' + err.data()));
  }
  Task<bool> sendReply(const int fd, const uint32_t id,
                       const std::string_view message) noexcept {

    co_return co_await writeSocket(
        fd, id, SSLString(FSCodeStr(OK) + ' ' + message.data()));
  }
  constexpr void setAES(const unsigned char *data) noexcept {
    this->_aes = std::make_unique<AESKey>(data);
  }

private:
  [[nodiscard]] bool handleValidation(const int fd) noexcept;
  [[nodiscard]] bool validationStep(const int fd) noexcept override;
  [[nodiscard]] bool switchAES(const int fd) noexcept;

  [[nodiscard]] static bool
  checkIfAuthorized(const std::span<unsigned char> key) noexcept;

  bool interpretCommandRSA(const SSLString &command) noexcept {
    if (command._length < COMMAND_LENGTH)
      return false;
    const std::string_view codeView(
        (const char *)(command._data),
        (const char *)(command._data + COMMAND_LENGTH));

    const FSCode code = FSStrCode(codeView);
    switch (code) {
    case AESK: {
      if (command._length < AES_KEY_BYTES + COMMAND_LENGTH)
        return false;
      this->_aes = std::make_unique<AESKey>(command._data + COMMAND_LENGTH);

      std::println("Switched to AES encryption");
    } break;
    case OK:
      break;
    case QUIT:
      return false;
      break;
    default:
      std::println("Invalid commmand for RSA communication");
      return false;
      break;
    case ERR:
      std::println("Error received");
      return false;
      break;
    }
    return true;
  }

protected:
  void readSocketCoro(const int fd) noexcept override;
  void writeSocketCoro(const int fd) noexcept override;

protected:
  void addPending(const int fd, uint32_t &id, std::coroutine_handle<> handle,
                  std::shared_ptr<StringOpt> &out) noexcept override;
  void addPendingWrite(const int fd, uint32_t &id,
                       std::coroutine_handle<> handle, bool &res,
                       SSLString &&out) noexcept override;

  template <typename T> struct Event {
    Event() = delete;
    Event(std::coroutine_handle<> handle, std::shared_ptr<T> opt,
          uint32_t &id) noexcept
        : handle(handle), msg(opt), id(id) {}
    std::coroutine_handle<> handle;
    std::shared_ptr<T> msg = nullptr;
    uint32_t &id;
  };
  template <typename T>
    requires std::same_as<T, bool>
  struct Event<T> {
    Event() = delete;
    Event(std::coroutine_handle<> handle, bool &opt, uint32_t &id,
          SSLString &&msg) noexcept
        : handle(handle), result(opt), msg(std::move(msg)), id(id) {}

    Event(Event &&) noexcept = default;
    Event &operator=(const Event &other) = delete;
    std::coroutine_handle<> handle;
    bool &result;
    SSLString msg;
    uint32_t &id;
  };

protected:
  struct AwaitableWrite final {

    AwaitableWrite(const uint32_t id, const int fd, SSLString &&str) noexcept
        : _id(id), _fd(fd), _msg(std::move(str)) {}
    bool _value = false;
    uint32_t _id;
    int _fd;
    SSLString _msg;

    constexpr bool await_ready() const noexcept { return false; }
    constexpr bool await_resume() noexcept { return this->_value; }
    void await_suspend(std::coroutine_handle<> handle) noexcept {
      FSCommunicator::getCommunicator().addPendingWrite(
          this->_fd, this->_id, handle, this->_value, std::move(this->_msg));
    }
  };
  struct AwaitableRead final {

    constexpr AwaitableRead(std::shared_ptr<StringOpt> val, uint32_t &id,
                            const int fd) noexcept
        : _value(std::move(val)), _id(id), _fd(fd) {}

    std::shared_ptr<StringOpt> _value =
        std::make_shared<StringOpt>(std::nullopt);
    uint32_t &_id;
    int _fd;
    constexpr bool await_ready() const noexcept { return false; }
    constexpr StringOpt await_resume() noexcept {
      return std::move(*this->_value);
    }
    void await_suspend(std::coroutine_handle<> handle) noexcept {
      FSCommunicator::getCommunicator().addPending(this->_fd, this->_id, handle,
                                                   this->_value);
    }
  };

public:
  AwaitableRead readSocket(const int fd, uint32_t &id) noexcept;

  AwaitableWrite writeSocket(const int fd, const uint32_t id,
                             SSLString &&command) noexcept;
  void shutdown() noexcept {
    std::unique_lock lock(this->_mutex);
    this->_pendingReads.store(0, std::memory_order_seq_cst);
    for (auto it = this->_pending.begin(); it != this->_pending.end();) {
      it->second.handle.resume();
      it = this->_pending.erase(it);
    }
    while (!this->_readQueue.empty()) {
      Event ev = this->_readQueue.pop();
      ev.handle.resume();
    }
    while (!this->_writeQueue.empty()) {
      Event ev = this->_writeQueue.pop();
      ev.handle.resume();
    }
  }

protected:
  std::atomic_uint32_t _pendingReads = 0;
  FSQueue<Event<StringOpt>> _readQueue;
  FSQueue<Event<bool>> _writeQueue;
  std::unordered_map<uint32_t, Event<StringOpt>> _pending;
  std::mutex _mutex;
};
