#pragma once
#include "../../../FSQueue/FSQueue.hpp"
#include "../../IFSCommunicator.h"
#include "../../ThreadPool/ThreadPool.hpp"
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

  void erase(const uint32_t id) noexcept override {
    std::unique_lock lock(this->_mutex);
    auto it = this->_pending.find(id);
    if (it != this->_pending.end())
      this->_pending.erase(it);
  };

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
  void addPending(const int fd, uint32_t &id,
                  std::coroutine_handle<> handle) noexcept override;
  void addPendingWrite(const int fd, uint32_t &id,
                       std::coroutine_handle<> handle, bool &res,
                       SSLString &&out) noexcept override;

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

    constexpr AwaitableRead(uint32_t &id, const int fd) noexcept
        : _id(id), _fd(fd) {}

    uint32_t &_id;
    int _fd;
    constexpr bool await_ready() const noexcept {
      std::unique_lock lock(FSCommunicator::_mutex);
      const auto it = FSCommunicator::_pending.find(this->_id);
      if (_id == 0 || it == FSCommunicator::_pending.end())
        return false;
      // if (!it->second._queue.empty()) {
      //   FSCommunicator::_pendingReads.fetch_add(1,
      //   std::memory_order_seq_cst);
      //
      //   ThreadPool::getPool().enqueue([this]() {
      //     FSCommunicator::getCommunicator().readSocketCoro(this->_fd);
      //   });
      //   return true;
      // }
      if (!it->second._queue.empty())
        return true;
      return false;
    }
    constexpr StringOpt await_resume() noexcept {
      std::unique_lock lock(FSCommunicator::_mutex);
      auto it = FSCommunicator::_pending.find(this->_id);
      if (it != FSCommunicator::_pending.end() && !it->second._queue.empty())
        return it->second._queue.pop();
      return std::nullopt;
    }
    void await_suspend(std::coroutine_handle<> handle) noexcept {
      FSCommunicator::getCommunicator().addPending(this->_fd, this->_id,
                                                   handle);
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
      if (it->second._handle)
        it->second._handle.resume();
      it = this->_pending.erase(it);
    }
    while (!this->_readQueue.empty()) {
      Event ev = this->_readQueue.pop();
      if (ev._handle)
        ev._handle.resume();
    }
    while (!this->_writeQueue.empty()) {
      Event ev = this->_writeQueue.pop();
      if (ev._handle)
        ev._handle.resume();
    }
  }

protected:
  inline static std::atomic_uint32_t _pendingReads = 0;
  inline static std::mutex _mutex;
  inline static FSQueue<Event<StringOpt>> _readQueue;
  inline static FSQueue<Event<bool>> _writeQueue;
  inline static std::unordered_map<uint32_t, Event<StringOpt>> _pending;
};
