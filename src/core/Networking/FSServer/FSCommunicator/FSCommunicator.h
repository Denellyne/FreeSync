#pragma once
#include "../../../FSQueue/FSQueue.hpp"
#include "../../IFSCommunicator.h"
#include <coroutine>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

class FSCommunicator final : public IFSCommunicator {
public:
  ~FSCommunicator() noexcept override = default;
  static FSCommunicator &getCommunicator() noexcept {
    static FSCommunicator comm{};
    return comm;
  }

  class Context;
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

  void erase(const int fd, const uint32_t id) noexcept {
    std::scoped_lock lock(this->_mutex, this->_readMutex);
    auto it = this->_contexts.find(fd);
    if (it != this->_contexts.end())
      it->second->erasePending(id);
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
        : _id(id), _fd(fd),
          _ctx(FSCommunicator::getCommunicator().getContext(this->_fd)) {}

    uint32_t &_id;
    int _fd;

    std::shared_ptr<FSCommunicator::Context> _ctx;
    constexpr bool await_ready() const noexcept {
      std::shared_lock lock(this->_ctx->_ctxReadMutex);
      const auto it = this->_ctx->_pending.find(this->_id);
      if (_id == 0 || it == this->_ctx->_pending.end())
        return false;

      if (!it->second._queue.empty())
        return true;
      return false;
    }
    constexpr StringOpt await_resume() noexcept {
      std::scoped_lock lock(this->_ctx->_ctxMutex, this->_ctx->_ctxReadMutex);
      auto it = this->_ctx->_pending.find(this->_id);
      std::println("aa");
      if (it == this->_ctx->_pending.end() || it->second._queue.empty())
        return std::nullopt;
      std::println("ASDAsd");
      return it->second._queue.pop();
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
    std::scoped_lock lock(this->_mutex, this->_readMutex);
    for (auto it = this->_contexts.begin(); it != this->_contexts.end();)
      it = this->_contexts.erase(it);
  }

public:
  class Context {
  public:
    Context() = delete;
    Context(const int fd) noexcept : _fd(fd) {}
    FSQueue<Event<StringOpt>> _readQueue;
    FSQueue<Event<bool>> _writeQueue;
    std::mutex _ctxMutex;
    std::shared_mutex _ctxReadMutex;
    std::unordered_map<uint32_t, Event<StringOpt>> _pending;
    std::atomic_uint32_t _pendingReads = 0;
    const int _fd = -1;
    void erasePending(const uint32_t id) noexcept {
      std::scoped_lock lock(this->_ctxMutex, this->_ctxReadMutex);
      auto it = this->_pending.find(id);
      if (it != this->_pending.end())
        this->_pending.erase(it);
    }

    void writeSocketCoro() noexcept;
    void readSocketCoro() noexcept;
    ~Context() noexcept {
      std::scoped_lock lock(this->_ctxMutex, this->_ctxReadMutex);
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
  };
  std::shared_ptr<Context> getContext(const int fd) noexcept {
    std::scoped_lock lock(this->_mutex, this->_readMutex);
    auto it = this->_contexts.find(fd);
    if (it != this->_contexts.end())
      return it->second;

    std::shared_ptr<Context> ctx = std::make_shared<Context>(fd);
    this->_contexts.try_emplace(fd, ctx);
    return ctx;
  }

protected:
  void createContext(const int fd) noexcept {
    std::scoped_lock lock(this->_mutex, this->_readMutex);
    this->_contexts.try_emplace(fd, std::make_shared<Context>(fd));
  };
  std::unordered_map<int, std::shared_ptr<Context>> _contexts;
  std::mutex _mutex;
  std::shared_mutex _readMutex;
};
