#pragma once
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

protected:
  [[nodiscard]] virtual bool validationStep(const int fd) noexcept = 0;

  virtual void readSocketCoro(const int fd) noexcept = 0;
  virtual void writeSocketCoro(const int fd) noexcept = 0;

  virtual void addPending(const int fd, uint32_t &id,
                          std::coroutine_handle<> handle,
                          std::shared_ptr<StringOpt> &out) noexcept = 0;

  virtual void addPendingWrite(const int fd, uint32_t &id,
                               std::coroutine_handle<> handle, bool &res,
                               SSLString &&out) noexcept = 0;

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

public:
  friend struct AwaitableRead readSocket(const int fd, uint32_t &id) noexcept;
  friend struct AwaitableWrite writeSocket(const int fd, const uint32_t id,
                                           SSLString &&command) noexcept;

  [[nodiscard]] virtual bool init(const int fd) noexcept = 0;
};
