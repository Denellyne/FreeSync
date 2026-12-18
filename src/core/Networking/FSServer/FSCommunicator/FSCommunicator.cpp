#include "FSCommunicator.h"
#include "../../../defines.hpp"
#include "../../ThreadPool/ThreadPool.hpp"

bool FSCommunicator::init(const int fd) noexcept {
  if (fd < 0)
    return false;

  this->_private = std::make_unique<RSAKey>(getCanonicalPath(PKEY_PATH), true);
  if (!this->_private || !this->_private->isOk()) {
    std::println("Unable to load private key");
    return false;
  }
  std::println("Initializing validation step");
  if (!this->handleValidation(fd)) [[unlikely]] {
    std::println("There was an error making a connection to the client, "
                 "validation step ");
    return false;
  }

  if (auto commandOpt = readSocketRSA(fd); !commandOpt.has_value())
    return false;
  else {
    if (!interpretCommandRSA(std::move(commandOpt.value())))
      return false;
  }
  return true;
}

bool FSCommunicator::switchAES(const int fd) noexcept {
  this->_aes = std::make_unique<AESKey>();
  if (!this->_aes || !this->_aes->isOk()) {
    std::println("Unable to generate AES key");
    return false;
  }
  const SSLString packet =
      FSProtocol::generatePacket(AESK, this->_aes->getKey());
  std::println("Packet generated");
  if (!this->writeToSocket(fd, packet)) {
    std::println("Unable to write AESKey to client");
    return false;
  }
  std::println("Switched to AES encryption");
  return true; // Check if received OK
}

bool FSCommunicator::checkIfAuthorized(
    const std::span<unsigned char> key) noexcept {
  if (key.size() > 512)
    return false;

  for (const auto &file : std::filesystem::directory_iterator(
           getCanonicalPath(CLIENTS_CERTS_PATH))) {
    if (file.is_directory())
      continue;

    if (int fd = open(file.path().c_str(), O_RDONLY, 0); fd < 0) {
      std::cerr << "Unable to open file " << file << "\n";
      return false;
    } else {
      unsigned char *buf = static_cast<unsigned char *>(mmap(
          nullptr, file.file_size(), PROT_READ, MAP_FILE | MAP_SHARED, fd, 0));
      if (key.size() == file.file_size() &&
          (memcmp(key.data(), buf, key.size()) == 0)) {
        munmap(buf, file.file_size());
        close(fd);
        return true;
      }
      munmap(buf, file.file_size());
      close(fd);
    }
  }
  return false;
}
bool FSCommunicator::handleValidation(const int fd) noexcept {

  if (!validationStep(fd)) {
    const std::string command = FSCodeStr(QUIT);
    bool _ = writePrimitive(fd, (void *)command.c_str(), command.length());

    std::println("Validation step failed");
    return false;
  }
  const std::string command = FSCodeStr(OK);
  if (!writePrimitive(fd, (void *)command.c_str(), command.length()))
    return false;

  std::println("Validation step success");
  return true;
}
bool FSCommunicator::validationStep(const int fd) noexcept {
  if (FILE *fp = fopen(getCanonicalPath(PUBKEY_PATH).data(), "r");
      fp == nullptr) {
    std::println("Unable to open own public key file");
    return false;
  } else {
    fseek(fp, 0, SEEK_END);
    const size_t length = ftell(fp);
    std::vector<unsigned char> key(length);
    rewind(fp);
    if (fread(key.data(), sizeof(unsigned char), length, fp) < length) {
      std::println("Unable to read own public key");
      fclose(fp);
      return false;
    }
    fclose(fp);
    alignas(ALIGNMENT) std::array<unsigned char, LENGTH_SIZE> lengthArr =
        toArray(length);
    key.insert(key.begin(), lengthArr.begin(), lengthArr.end());
    if (!writePrimitive(fd, key.data(), LENGTH_SIZE + length)) {
      std::println("Unable to send primitive string");
      return false;
    }
    key.clear();
    if (!readPacket(fd, lengthArr.data(), LENGTH_SIZE)) {
      std::println("Unable to read key length");
      return false;
    }
    auto clientKeyLengthOpt = toNumber(lengthArr);
    if (!clientKeyLengthOpt.has_value()) {
      std::println("Unable to get key length");
      return false;
    }
    const size_t clientKeyLength = clientKeyLengthOpt.value();
    if (clientKeyLength > 1024) {
      std::println("Key is to large to be a RSA Key");
      return false;
    }
    key.resize(clientKeyLength);
    if (!readPacket(fd, key.data(), clientKeyLength)) {
      std::println("Unable to read key");
      return false;
    }
    if (!checkIfAuthorized(key)) {
      std::println("Key is not authorized");
      return false;
    }
    this->_public = std::make_unique<RSAKey>(key);
    if (!this->_public || !this->_public->isOk()) {
      std::println("Unable to load public key");
      return false;
    }

    return true;
  }
}
FSCommunicator::AwaitableWrite
FSCommunicator::writeSocket(const int fd, const uint32_t id,
                            SSLString &&command) noexcept {
  return AwaitableWrite(id, fd, std::move(command));
}
FSCommunicator::AwaitableRead
FSCommunicator::readSocket(const int fd, uint32_t &id) noexcept {
  return FSCommunicator::AwaitableRead(id, fd);
}
void FSCommunicator::Context::writeSocketCoro() noexcept {
  static std::mutex mutex{};

  if (std::unique_lock<std::mutex> lock(mutex, std::defer_lock);
      lock.try_lock()) {
    while (!this->_writeQueue.empty()) {
      Event<bool> event = this->_writeQueue.pop();
      event._result = FSCommunicator::getCommunicator().writeToSocketAES(
          this->_fd, event._id, event._msg);
      std::coroutine_handle<> handle = event._handle;
      ThreadPool::getPool().enqueue([handle]() { handle.resume(); });
    }
  }
}

void FSCommunicator::Context::readSocketCoro() noexcept {
  static std::mutex mutex{};

  const auto failureCleanup = [this]() {
    std::vector<std::coroutine_handle<>> handles;
    {
      std::scoped_lock readLock(this->_ctxMutex, this->_ctxReadMutex);
      this->_pendingReads.store(0, std::memory_order_seq_cst);
      for (auto it = this->_pending.begin(); it != this->_pending.end();) {
        if (it->second._handle) {
          handles.emplace_back(it->second._handle);
          it->second._handle = nullptr;
        }

        it = this->_pending.erase(it);
      }
      while (!this->_readQueue.empty()) {
        Event ev = this->_readQueue.pop();
        handles.emplace_back(ev._handle);
        ev._handle = nullptr;
      }
    }
    for (const auto &handle : handles)
      handle.resume();
  };

  if (std::unique_lock<std::mutex> lock(mutex, std::defer_lock);
      lock.try_lock()) {
    alignas(32) std::array<unsigned char, LENGTH_SIZE> idArr;
    while (this->_pendingReads.load(std::memory_order_seq_cst) > 0) {
      if (!FSCommunicator::getCommunicator().readPacket(this->_fd, idArr.data(),
                                                        LENGTH_SIZE)) {
        lock.unlock();
        failureCleanup();
        std::println("Error reading socket\n");
        return;
      }
      if (auto idOpt = toNumber(idArr); !idOpt.has_value()) {
        lock.unlock();
        failureCleanup();
        std::println("Error getting id\n");
        return;
      } else {
        StringOpt opt =
            FSCommunicator::getCommunicator().readSocketAES(this->_fd);
        if (!opt.has_value()) {
          lock.unlock();
          failureCleanup();
          std::println("Error reading packet\n");
          return;
        }
        this->_pendingReads.fetch_sub(1, std::memory_order_seq_cst);
        const uint32_t id = idOpt.value();
        std::scoped_lock readLock(this->_ctxMutex, this->_ctxReadMutex);
        if (auto it = this->_pending.find(id); it != this->_pending.end()) {
          it->second._queue.enqueue(std::move(opt));
          std::coroutine_handle<> handle = it->second._handle;
          it->second._handle = nullptr;
          if (handle)
            ThreadPool::getPool().enqueue([handle]() { handle.resume(); });
        } else {
          Event<StringOpt> event = this->_readQueue.pop();
          event._id = id;
          event._queue.enqueue(std::move(opt));
          std::coroutine_handle<> handle = event._handle;
          event._handle = nullptr;
          this->_pending.emplace(id, std::move(event));
          ThreadPool::getPool().enqueue([handle]() { handle.resume(); });
        }
      }
    }
  }
}

void FSCommunicator::addPendingWrite(const int fd, uint32_t &id,
                                     std::coroutine_handle<> handle, bool &res,
                                     SSLString &&out) noexcept {
  std::shared_ptr<Context> ctx = this->getContext(fd);
  ctx->_writeQueue.enqueue(Event<bool>(handle, res, id, std::move(out)));
  ctx->writeSocketCoro();
}
void FSCommunicator::addPending(const int fd, uint32_t &id,
                                const std::coroutine_handle<> handle) noexcept {

  std::shared_ptr<Context> ctx = this->getContext(fd);
  {
    std::scoped_lock lock(ctx->_ctxMutex, ctx->_ctxReadMutex);
    if (id == 0)
      ctx->_readQueue.enqueue(Event<StringOpt>(handle, id));
    else {
      auto it = ctx->_pending.find(id);
      if (it == ctx->_pending.end())
        ctx->_pending.try_emplace(id, handle, id);
      else
        it->second._handle = handle;
    }
  }
  ctx->_pendingReads.fetch_add(1, std::memory_order_seq_cst);
  ctx->readSocketCoro();
}
// std::shared_future<StringOpt>
// FSCommunicator::readSocket(const int fd, const uint32_t id) noexcept {
//   this->_pending[id] = Event{._future{}, ._promise{}, .packetSize = -1};
// }
