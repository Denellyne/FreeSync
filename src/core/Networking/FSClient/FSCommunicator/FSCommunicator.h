#pragma once
#include "../../../FSQueue/FSQueue.hpp"
#include "../../IFSCommunicator.h"
#include <coroutine>
#include <mutex>
#include <optional>
#include <shared_mutex>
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

  void erase(const uint32_t id) noexcept {
    std::scoped_lock lock(this->_mutex, this->_readMutex);
    auto it = this->_pending.find(id);
    if (it != this->_pending.end())
      this->_pending.erase(it);
  };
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
      std::scoped_lock lock(FSCommunicator::_readMutex, FSCommunicator::_mutex);
      const auto it = FSCommunicator::_pending.find(this->_id);
      if (_id == 0 || it == FSCommunicator::_pending.end())
        return false;
      if (!it->second._queue.empty()) {
        FSCommunicator::_pendingReads.fetch_add(1, std::memory_order_seq_cst);
        return true;
      }
      return false;
    }
    constexpr StringOpt await_resume() noexcept {
      std::shared_lock lock(FSCommunicator::_readMutex);
      auto it = FSCommunicator::_pending.find(this->_id);
      if (it == FSCommunicator::_pending.end() || it->second._queue.empty())
        return std::nullopt;
      return it->second._queue.pop();
    }
    void await_suspend(std::coroutine_handle<> handle) noexcept {
      FSCommunicator::getCommunicator().addPending(this->_fd, this->_id,
                                                   handle);
    }
  };

  AwaitableRead readSocket(const int fd, uint32_t &id) noexcept;
  // Awaitable<StringOpt> readSocketNew(const int fd,
  //                                    uint32_t &id) noexcept override;

  AwaitableWrite writeSocket(const int fd, const uint32_t id,
                             SSLString &&command) noexcept;

protected:
  inline static std::atomic_uint32_t _pendingReads = 0;
  inline static std::mutex _mutex;
  inline static std::shared_mutex _readMutex;
  inline static FSQueue<Event<StringOpt>> _readQueue;
  inline static FSQueue<Event<bool>> _writeQueue;
  inline static std::unordered_map<uint32_t, Event<StringOpt>> _pending;
  [[nodiscard]] bool validationStep(const int fd) noexcept override;
  [[nodiscard]] bool switchAES(const int fd) noexcept;

  void readSocketCoro(const int fd) noexcept;
  void writeSocketCoro(const int fd) noexcept;

  void addPending(const int fd, uint32_t &id,
                  std::coroutine_handle<> handle) noexcept override;
  void addPendingWrite(const int fd, uint32_t &id,
                       std::coroutine_handle<> handle, bool &res,
                       SSLString &&out) noexcept override;
};
