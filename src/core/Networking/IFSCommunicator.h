#pragma once
#include "../FSQueue/FSQueue.hpp"
#include "FSProtocol.h"
#include <coroutine>

template <typename T>
concept IsTrivial = std::is_arithmetic_v<T>;

class IFSCommunicator : public FSProtocol {
public:
  constexpr IFSCommunicator() noexcept {
    this->_private =
        std::make_unique<RSAKey>(getCanonicalPath(PKEY_PATH), true);
    if (!this->_private || !this->_private->isOk()) {
      std::println("Unable to load private key");
      exit(EXIT_FAILURE);
    }
  }
  virtual ~IFSCommunicator() noexcept = default;
  virtual void erase(const uint32_t id) noexcept {};

protected:
  [[nodiscard]] virtual bool validationStep(const int fd) noexcept = 0;

  virtual void readSocketCoro(const int fd) noexcept = 0;
  virtual void writeSocketCoro(const int fd) noexcept = 0;

  virtual void addPending(const int fd, uint32_t &id,
                          std::coroutine_handle<> handle) noexcept = 0;

  virtual void addPendingWrite(const int fd, uint32_t &id,
                               std::coroutine_handle<> handle, bool &res,
                               SSLString &&out) noexcept = 0;

  template <typename T> struct Event {
    Event() = delete;
    Event(std::coroutine_handle<> handle, uint32_t &id) noexcept
        : _handle(handle), _id(id) {}
    Event(Event &&other) noexcept
        : _id(other._id), _handle(other._handle),
          _queue(std::move(other._queue)) {}
    std::coroutine_handle<> _handle;
    FSQueue<T> _queue{};
    uint32_t &_id;
  };
  template <typename T>
    requires std::same_as<T, bool>
  struct Event<T> {
    Event() = delete;
    Event(std::coroutine_handle<> handle, bool &opt, uint32_t &id,
          SSLString &&msg) noexcept
        : _handle(handle), _result(opt), _msg(std::move(msg)), _id(id) {}

    Event(Event &&) noexcept = default;
    Event &operator=(const Event &other) = delete;
    std::coroutine_handle<> _handle;
    bool &_result;
    SSLString _msg;
    uint32_t &_id;
  };

public:
  friend struct AwaitableRead readSocket(const int fd, uint32_t &id) noexcept;
  friend struct AwaitableWrite writeSocket(const int fd, const uint32_t id,
                                           SSLString &&command) noexcept;

  [[nodiscard]] virtual bool init(const int fd) noexcept = 0;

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
};
