#pragma once
#include "../../../FSQueue/FSQueue.hpp"
#include "../../IFSCommunicator.h"
#include <coroutine>
#include <mutex>
#include <unordered_map>

class FSCommunicator final : public IFSCommunicator {
public:
  constexpr FSCommunicator(const int fd) noexcept {
    this->_error = this->init(fd);
  }
  ~FSCommunicator() noexcept override = default;

  static FSCommunicator &getCommunicator(const int fd = -1) noexcept {
    static FSCommunicator comm(fd);
    return comm;
  }
  [[nodiscard]] bool init(const int fd) noexcept override;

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

  AwaitableRead readSocket(const int fd, uint32_t &id) noexcept;
  // Awaitable<StringOpt> readSocketNew(const int fd,
  //                                    uint32_t &id) noexcept override;

  AwaitableWrite writeSocket(const int fd, const uint32_t id,
                             SSLString &&command) noexcept;

protected:
  std::atomic_uint32_t _pendingReads = 0;
  FSQueue<Event<StringOpt>> _readQueue;
  FSQueue<Event<bool>> _writeQueue;
  std::unordered_map<uint32_t, Event<StringOpt>> _pending;
  std::mutex _mutex;
  [[nodiscard]] bool validationStep(const int fd) noexcept override;
  [[nodiscard]] bool switchAES(const int fd) noexcept;

  void readSocketCoro(const int fd) noexcept override;
  void writeSocketCoro(const int fd) noexcept override;

  void addPending(const int fd, uint32_t &id, std::coroutine_handle<> handle,
                  std::shared_ptr<StringOpt> &out) noexcept override;
  void addPendingWrite(const int fd, uint32_t &id,
                       std::coroutine_handle<> handle, bool &res,
                       SSLString &&out) noexcept override;
};
