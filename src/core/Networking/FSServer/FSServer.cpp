#include "FSServer.h"
#include "../../Compressor/Compressor.h"
#include "../../Node/LTree.h"
#include "../../defines.hpp"
#include <algorithm>
#include <cstring>
#include <fcntl.h>
#include <ranges>
#include <span>
#include <string>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/select.h>
#include <sys/socket.h>

FSServer::FSServer(std::atomic_bool &running) noexcept : _running(running) {
  std::error_code ec;
  std::filesystem::create_directory(TEMP_FOLDER, ec);
  if (ec) {
    std::println("Unable to create temporary folder: {}", ec.message());
    this->_error = true;
    return;
  }

  if (const bool res =
          std::filesystem::exists(getCanonicalPath(CLIENTS_CERTS_PATH), ec);
      ec || !res) {
    std::println("Clients folder doesn't exist or another error occured");
    this->_error = true;
    return;
  }
  int opt = 1;
  struct timeval timeout;
  timeout.tv_sec = 10;
  timeout.tv_usec = 0;
  if ((this->_serverFD = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0)) < 0)
      [[unlikely]] {
    this->_error = true;
    return;
  }

  if (setsockopt(this->_serverFD, SOL_SOCKET, SO_REUSEADDR | SO_REUSEPORT, &opt,
                 sizeof(opt)) != 0) [[unlikely]] {
    this->_error = true;
    return;
  }
  if (setsockopt(this->_serverFD, SOL_SOCKET, SO_RCVTIMEO, &timeout,
                 sizeof(timeout)) != 0) [[unlikely]] {
    this->_error = true;
    return;
  }
  if (setsockopt(this->_serverFD, SOL_SOCKET, SO_SNDTIMEO, &timeout,
                 sizeof(timeout)) != 0) [[unlikely]] {
    this->_error = true;
    return;
  }

  int yes = 1;
  setsockopt(this->_serverFD, SOL_SOCKET, SO_KEEPALIVE, &yes, sizeof(yes));

  int idle = 120;
  int intvl = 30;
  int cnt = 5;

  if (setsockopt(this->_serverFD, IPPROTO_TCP, TCP_KEEPIDLE, &idle,
                 sizeof(idle)) != 0) [[unlikely]] {
    this->_error = true;
    return;
  }
  if (setsockopt(this->_serverFD, IPPROTO_TCP, TCP_KEEPINTVL, &intvl,
                 sizeof(intvl)) != 0) [[unlikely]] {
    this->_error = true;
    return;
  }
  if (setsockopt(this->_serverFD, IPPROTO_TCP, TCP_KEEPCNT, &cnt,
                 sizeof(cnt)) != 0) [[unlikely]] {
    this->_error = true;
    return;
  }
  this->_sockAddr.sin_family = AF_INET;
  this->_sockAddr.sin_addr.s_addr = INADDR_ANY;
  this->_sockAddr.sin_port = htons(PORT);
  if (bind(this->_serverFD,
           reinterpret_cast<struct sockaddr *>(&this->_sockAddr),
           sizeof(this->_sockAddr)) < 0) [[unlikely]] {
    this->_error = true;
    return;
  }
  // if (!this->_manager) {
  //   std::println("Manager was unable to start");
  //   this->_error = true;
  //   return;
  // }

  FSServer::Callbacks::addNode = std::bind_front(&FSServer::addNewNode, this);
  FSServer::Callbacks::getNode =
      std::bind_front(&FSLList<Request>::getNode, &this->_list);
  FSServer::Callbacks::removeNode =
      std::bind_front(&FSServer::removeNode, this);
  FSServer::Callbacks::processTransactions =
      std::bind(&FSServer::processTransactions, this);
}

void FSServer::run() noexcept {

  // this->_pool.enqueue([this] { this->_manager.run(this->_running); });
  std::cout << "Server listening on port " << PORT << '\n';
  if (listen(this->_serverFD, 64) < 0) [[unlikely]] {
    this->_error = true;
    return;
  }
  // socklen_t addrlen = sizeof(this->_sockAddr);

  std::vector<std::shared_ptr<FSServer::Connection>> clientList;

  int clientFd = -1;

  while (this->_running.load()) {
    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 1000000;
    fd_set readfds;
    fd_set writefds;
    FD_ZERO(&readfds);
    FD_ZERO(&writefds);
    int maxfd = -1;
    if (this->_serverFD >= 0 && this->_serverFD < FD_SETSIZE) {
      FD_SET(this->_serverFD, &readfds);
      maxfd = this->_serverFD;
    }

    for (const auto &client : clientList) {
      const int fd = client->getFd();
      if (fd < 0 || fd >= FD_SETSIZE || client->isBusy())
        continue;
      FD_SET(fd, &readfds);
      maxfd = std::max(fd, maxfd);
    }

    if (maxfd < 0)
      continue;

    if (const int activity =
            select(maxfd + 1, &readfds, &writefds, nullptr, &tv);
        activity < 0) {
      std::println("{}", std::strerror(errno));
      continue;
    }
    if (this->_serverFD >= 0 && FD_ISSET(this->_serverFD, &readfds)) {
      clientFd = accept4(this->_serverFD, nullptr, nullptr, SOCK_NONBLOCK);
      if (clientFd < 0) {
        std::println("{}", std::strerror(errno));
        continue;
      }

      clientList.emplace_back(std::make_shared<FSServer::Connection>(clientFd));
    }

    for (auto it = clientList.begin(); it != clientList.end();) {
      const std::shared_ptr<FSServer::Connection> con = *it;
      const int fd = con->getFd();
      if (con->error() || fd < 0 || fd >= FD_SETSIZE) [[unlikely]] {
        it = clientList.erase(it);
        continue;
      }

      if (!con->isBusy() && FD_ISSET(fd, &readfds)) {
        con->setBusy();
        this->_pool.enqueue([con]() { FSServer::Connection::run(con); });
      }
      ++it;
    }
  }

  for (auto it = clientList.begin(); it != clientList.end();) {
    const std::shared_ptr<FSServer::Connection> con = *it;
    con->shutdown();
    it = clientList.erase(it);
  }
  this->_pool.shutdown();
  FSCommunicator::getCommunicator().shutdown();
}

// Connection

FSServer::Connection::Connection(const int fd) noexcept : _fd(fd) {
  // this->_private = std::make_unique<RSAKey>(getCanonicalPath(PKEY_PATH),
  // true); if (!this->_private || !this->_private->isOk()) {
  //   std::println("Unable to load private key");
  //   this->_error.store(true);
  //   return;
  // }

  struct timeval timeout;
  timeout.tv_sec = 15;
  timeout.tv_usec = 0;
  if (setsockopt(this->_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout,
                 sizeof(timeout)) != 0) [[unlikely]] {
    this->_error.store(true);
    return;
  }
  if (setsockopt(this->_fd, SOL_SOCKET, SO_SNDTIMEO, &timeout,
                 sizeof(timeout)) != 0) [[unlikely]] {
    this->_error.store(true);
    return;
  }

  int yes = 1;
  setsockopt(this->_fd, SOL_SOCKET, SO_KEEPALIVE, &yes, sizeof(yes));

  int idle = 3;
  int intvl = 5;
  int cnt = 5;

  if (setsockopt(this->_fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle)) !=
      0) [[unlikely]] {
    this->_error.store(true);
    return;
  }
  if (setsockopt(this->_fd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl,
                 sizeof(intvl)) != 0) [[unlikely]] {
    this->_error.store(true);
    return;
  }
  if (setsockopt(this->_fd, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt)) != 0)
      [[unlikely]] {
    this->_error.store(true);
    return;
  }

  if (!FSCommunicator::getCommunicator().init(this->_fd))
    this->_error.store(true);
}

FSCommunicator::DetachedTask
FSServer::Connection::interpretCommand(std::shared_ptr<Connection> self,
                                       SSLString &&command,
                                       const uint32_t id) noexcept {
  if (command._length < COMMAND_LENGTH)
    co_return;

  const std::string_view codeView(
      reinterpret_cast<const char *>(command._data),
      reinterpret_cast<const char *>(command._data + COMMAND_LENGTH));
  const uint32_t dataViewLength = command._length > COMMAND_LENGTH + 1
                                      ? command._length - COMMAND_LENGTH - 1
                                      : 0;
  std::span<const unsigned char> dataView{};
  if (dataViewLength > 0)
    dataView = std::span<const unsigned char>(
        command._data + COMMAND_LENGTH + 1, dataViewLength);

  const FSCode code = FSStrCode(codeView);
  switch (code) {
  case DEL: {
    if (dataView.empty()) {
      self->setError(
          !co_await FSCommunicator::getCommunicator().sendErrorMessage(
              self->_fd, id, "No path was passed"));
      co_return;
    }

    auto split =
        std::string{dataView.cbegin(), dataView.cend()} |
        std::views::split(' ') |
        std::views::transform([](auto &&rg) { return std::string_view{rg}; }) |
        std::ranges::to<std::vector<std::string>>();
    std::vector<std::string> context = {};
    std::vector<Request> requests;
    alignas(ALIGNMENT) std::array<char, 64> arr;
    if (const auto current = Node::getHeadFile(); !current.has_value()) {
      std::println("Unable to get current head file");
      self->setError(
          !co_await FSCommunicator::getCommunicator().sendErrorMessage(
              self->_fd, id, "Internal Error"));
      co_return;
      break;
    } else
      memcpy(arr.data(), current.value().data(), 64);

    LTree tree = LTree(arr, "/FreeSync", true);
    for (const auto &file : split) {
      if (!tree.exists(file)) {
        self->setError(
            !co_await FSCommunicator::getCommunicator().sendErrorMessage(
                self->_fd, id, file + " doesn't exist"));
        co_return;
      }

      requests.emplace_back(file);
    }

    FSServer::Callbacks::addNode(std::move(requests));
    self->setError(!co_await FSCommunicator::getCommunicator().sendReply(
        self->_fd, id, "Delete transaction sent successfully"));

    FSServer::Callbacks::processTransactions();
    co_return;
  } break;
  case RETR: {
    if (dataView.empty()) {
      self->setError(
          !co_await FSCommunicator::getCommunicator().sendErrorMessage(
              self->_fd, id, "No path was passed"));
      co_return;
    }

    if (const auto current = Node::getHeadFile(); !current.has_value()) {
      std::println("Unable to get current head file");
      break;
    } else {
      alignas(ALIGNMENT) std::array<char, 64> arr;
      memcpy(arr.data(), current.value().data(), 64);
      LTree tree = LTree(arr, "/FreeSync", true);
      if (auto fileOpt = tree.getChildFile(
              std::string{dataView.cbegin(), dataView.cend()});
          !fileOpt.has_value()) {
        self->setError(
            !co_await FSCommunicator::getCommunicator().sendErrorMessage(
                self->_fd, id, fileOpt.error()));
        co_return;

      } else {
        std::println("Sending {}",
                     std::string{dataView.cbegin(), dataView.cend()});
        DiskFile file = std::move(fileOpt.value());
        const std::string hash = Node::hash(file.toSpan());
        Compressor comp(file.toSpan());

        while (!comp._finished) {
          const std::string dataHeader = FSCodeStr(DATA);
          std::vector<unsigned char> buf;
          if (!comp.compressData(buf)) {
            self->setError(
                !co_await FSCommunicator::getCommunicator().sendErrorMessage(
                    self->_fd, id, "Unable to compress chunk"));
            co_return;
          }
          buf.insert(buf.begin(), dataHeader.begin(), dataHeader.end());

          if (const bool res =
                  co_await FSCommunicator::getCommunicator().writeSocket(
                      self->_fd, id, SSLString(buf));
              !res) {
            std::println("Failed to send a packet to the client");
            self->_error.store(true);
            co_return;
          }
        }

        if (const bool res =
                co_await FSCommunicator::getCommunicator().writeSocket(
                    self->_fd, id, SSLString(FSCodeStr(OK)));
            !res) {
          std::println("Failed to send a packet to the client");
          self->_error.store(true);
          co_return;
        }
        std::println("Finished sending file");

        if (const bool res =
                co_await FSCommunicator::getCommunicator().writeSocket(
                    self->_fd, id, SSLString(hash));
            !res) {
          std::println("Unable to send hash to client");
          self->_error.store(true);
          co_return;
        }
      }
    }
  } break;
  case STRU: {
    if (dataView.empty()) {
      self->setError(
          !co_await FSCommunicator::getCommunicator().sendErrorMessage(
              self->_fd, id, "No path was passed"));
      co_return;
    }

    auto split =
        std::string{dataView.cbegin(), dataView.cend()} |
        std::views::split(' ') |
        std::views::transform([](auto &&rg) { return std::string_view{rg}; }) |
        std::ranges::to<std::vector<std::string>>();

    if (std::ranges::distance(split) % 3 != 0) {
      self->setError(
          !co_await FSCommunicator::getCommunicator().sendErrorMessage(
              self->_fd, id,
              "Every file should have a corresponding server "
              "path and also a executable information"));
      co_return;
    }

    auto pairView = split | std::views::adjacent<3> | std::views::stride(3);

    std::vector<Request> requests;
    std::vector<int> reqIds;

    std::vector<std::string> context = {};
    for (const auto &[fsPath, executable, reqIdStr] : pairView) {
      const uint32_t reqId = std::stoul(reqIdStr);
      reqIds.emplace_back(reqId);

      if (const auto valOpt = Node::validatePath(fsPath, context);
          !valOpt.has_value()) {
        self->setError(
            !co_await FSCommunicator::getCommunicator().sendErrorMessage(
                self->_fd, id,
                "Path must be a valid path: " + std::string(valOpt.error())));
        co_return;
      } else
        requests.emplace_back(std::move(fsPath), executable[0] == '1', reqId);
    }

    const uint64_t nodeId = FSServer::Callbacks::addNode(std::move(requests));
    if (!co_await FSCommunicator::getCommunicator().sendReply(self->_fd, id,
                                                              "")) {
      std::println("Unable to confirm node");
      FSServer::Callbacks::removeNode(nodeId);
      self->_error.store(true);
      co_return;
    }
    for (const auto reqId : reqIds)
      ThreadPool::getPool().enqueue(
          [self, nodeId, reqId] { self->receiveFile(nodeId, reqId); });

    co_return;

  } break;
  case ATTR: {
    if (dataView.empty()) {
      self->setError(
          !co_await FSCommunicator::getCommunicator().sendErrorMessage(
              self->_fd, id, "No path was passed"));
      co_return;
    }

    if (const auto current = Node::getHeadFile(); !current.has_value()) {
      std::println("Unable to get current head file");
      break;
    } else {
      alignas(ALIGNMENT) std::array<char, 64> arr;
      memcpy(arr.data(), current.value().data(), 64);
      LTree tree = LTree(arr, "/FreeSync", true);
      const std::string path(dataView.cbegin(), dataView.cend());
      const size_t filePos = path.find_last_of('/');
      if (filePos == std::string::npos) {
        self->setError(
            !co_await FSCommunicator::getCommunicator().sendErrorMessage(
                self->_fd, id, "Path must be a valid path"));
        co_return;
      }
      const std::string dirPath = path.substr(0, filePos);
      const std::string entry = path.substr(filePos + 1, path.size());
      if (const auto treeOpt = tree.getChildTree(dirPath);
          !treeOpt.has_value()) {
        self->setError(
            !co_await FSCommunicator::getCommunicator().sendErrorMessage(
                self->_fd, id, "Unable to find folder"));
        co_return;
      } else {
        for (const auto &child : treeOpt->getChildren())
          if (child._fileName == entry) {
            std::string msgRaw;
            std::string type = "FILE ";
            std::string nlink = "1 ";
            const std::string fileSize =
                std::to_string(child.getFileSize()) + ' ';
            const std::string modificationDate =
                std::to_string(child.getModificationDate());
            if (child._entry == DIRECTORY) {
              type = "DIRECTORY ";

              alignas(ALIGNMENT) std::array<char, 64> hash;
              memcpy(hash.data(), child._hash.data(), 64);
              const LTree subTree = LTree(
                  hash, treeOpt->getFileName() + '/' + child._fileName, false);
              if (const auto dirOpt = subTree.getChildTree(entry);
                  !dirOpt.has_value()) {
                self->setError(!co_await FSCommunicator::getCommunicator()
                                    .sendErrorMessage(self->_fd, id,
                                                      "Unable to find folder"));
                co_return;
              } else
                nlink = std::to_string(2 + dirOpt->getChildren().size()) + " ";
            } else {
              if (child._entry != REGULAR_FILE)
                type = "EXECUTABLE ";
            }
            msgRaw += type;
            msgRaw += nlink;
            msgRaw += fileSize;
            msgRaw += modificationDate;
            self->setError(
                !co_await FSCommunicator::getCommunicator().sendReply(
                    self->_fd, id, msgRaw));
            co_return;
          }
        self->setError(
            !co_await FSCommunicator::getCommunicator().sendErrorMessage(
                self->_fd, id, "Unable to find folder"));
        co_return;
      }
    }
  } break;
  // case INV: {
  //   this->_aes = nullptr;
  // } break;
  case AESK: {
    if (command._length < AES_KEY_BYTES + COMMAND_LENGTH) {
      self->_error.store(true);
      co_return;
    }
    FSCommunicator::getCommunicator().setAES(command._data + COMMAND_LENGTH);
    std::println("Switched to AES encryption");
  } break;
  case ITER: {

    if (dataView.empty()) {

      self->setError(
          !co_await FSCommunicator::getCommunicator().sendErrorMessage(
              self->_fd, id, "No path was passed"));
      co_return;
    }

    if (const auto current = Node::getHeadFile(); !current.has_value()) {
      std::println("Unable to get current head file");
      self->setError(
          !co_await FSCommunicator::getCommunicator().sendErrorMessage(
              self->_fd, id, "Unable to get current head file"));
      co_return;
      break;
    } else {
      alignas(ALIGNMENT) std::array<char, 64> arr;
      memcpy(arr.data(), current.value().data(), 64);
      LTree tree = LTree(arr, "/FreeSync", true);
      const std::string path(dataView.cbegin(), dataView.cend());
      if (const auto treeOpt = tree.getChildTree(path); !treeOpt.has_value()) {
        self->setError(
            !co_await FSCommunicator::getCommunicator().sendErrorMessage(
                self->_fd, id, "Unable to find folder"));
        co_return;

      } else {
        std::string msgRaw;
        const auto &children = treeOpt.value().getChildren();
        for (const auto &child : children)
          msgRaw += child._fileName + '\n';

        self->setError(!co_await FSCommunicator::getCommunicator().sendReply(
            self->_fd, id, msgRaw));
      }
    }
  } break;
  case LIST: {
    if (dataView.empty()) {
      self->setError(
          !co_await FSCommunicator::getCommunicator().sendErrorMessage(
              self->_fd, id, "No path was passed"));

      co_return;
    }

    if (const auto current = Node::getHeadFile(); !current.has_value()) {
      std::println("Unable to get current head file");
      break;
    } else {
      alignas(ALIGNMENT) std::array<char, 64> arr;
      memcpy(arr.data(), current.value().data(), 64);
      LTree tree = LTree(arr, "/FreeSync", true);
      const std::string path(dataView.cbegin(), dataView.cend());
      if (const auto treeOpt = tree.getChildTree(path); !treeOpt.has_value()) {
        self->setError(
            !co_await FSCommunicator::getCommunicator().sendErrorMessage(
                self->_fd, id, "Unable to find folder"));
        co_return;
      } else {
        std::string msgRaw;
        const auto &children = treeOpt.value().getChildren();
        for (const auto &child : children) {
          std::string entry = "File - ";
          std::string fileSize = "0 - ";
          if (child._entry == DIRECTORY)
            entry = "Directory - ";
          else {
            fileSize = prettyFileSize(child.getFileSize()) + " - ";
            if (child._entry != REGULAR_FILE)
              entry = "Executable - ";
          }
          msgRaw += entry + fileSize + child._fileName + '\n';
        }
        self->setError(!co_await FSCommunicator::getCommunicator().sendReply(
            self->_fd, id, msgRaw));
        co_return;
      }
    }

  } break;
  case MOV:
    break;
  case OK:
    break;

  case QUIT:
    self->_error.store(true);
    co_return;
    break;

  case ERR:
    std::println("{}", command.toString());
    std::println("Error received");
    self->_error.store(true);
    co_return;
    break;
  case DATA:
    std::println("Shouldn't be receiving a data packet");
    self->_error.store(true);
    co_return;
  case PING:
    self->setError(!co_await FSCommunicator::getCommunicator().sendReply(
        self->_fd, id, "Alive"));
    co_return;
  case AUTH:
  case AES:
    break;
  case HASH:
    if (dataView.empty()) {
      self->setError(
          !co_await FSCommunicator::getCommunicator().sendErrorMessage(
              self->_fd, id, "No path was passed"));
      co_return;
    }

    if (const auto current = Node::getHeadFile(); !current.has_value()) {
      std::println("Unable to get current head file");
      break;
    } else {
      alignas(ALIGNMENT) std::array<char, 64> arr;
      memcpy(arr.data(), current.value().data(), 64);
      LTree tree = LTree(arr, "/FreeSync", true);
      const std::string path(dataView.cbegin(), dataView.cend());
      if (const auto &fileOpt = tree.getChildFile(path); !fileOpt.has_value()) {
        self->setError(
            !co_await FSCommunicator::getCommunicator().sendErrorMessage(
                self->_fd, id, "Unable to get final decompressed file"));
        co_return;
      } else if (const DiskFile &file = fileOpt.value(); !file) {
        self->setError(
            !co_await FSCommunicator::getCommunicator().sendErrorMessage(
                self->_fd, id, "File found an error"));
        co_return;
      } else {
        self->setError(!co_await FSCommunicator::getCommunicator().sendReply(
            self->_fd, id, Node::hash(file.toSpan())));
        co_return;
      }
    }
    self->setError(!co_await FSCommunicator::getCommunicator().sendErrorMessage(
        self->_fd, id, "Unable to find child"));
    break;
  }
  co_return;
}

FSCommunicator::Task<bool>
FSServer::Connection::confirmFile(Request &req, const uint32_t id) noexcept {
  Decompressor decom(req.file.getFilePath());
  req.hash = Node::hash(decom.getData());
  uint32_t _id = id;
  if (StringOpt msgOpt =
          co_await FSCommunicator::getCommunicator().readSocket(this->_fd, _id);
      !msgOpt.has_value()) {
    std::println("Unable to get the client hash, closing connection");
    co_await FSCommunicator::getCommunicator().sendErrorMessage(
        this->_fd, id, "Unable to get the client hash, closing connection");
    co_return false;
  } else {
    const SSLString msg = std::move(msgOpt.value());
    if (const FSCode answer =
            FSStrCode(std::string_view((char *)msg._data, COMMAND_LENGTH));
        answer != OK) {
      std::println("The client sent an error");
      co_return false;
    }

    if (msg._length - (COMMAND_LENGTH + 1) != req.hash.size()) {
      std::println("Message has different length than our hash");
      co_await FSCommunicator::getCommunicator().sendErrorMessage(
          this->_fd, id, "Message has different length than our hash");
      co_return false;
    }
    std::span<const unsigned char> dataView = std::span<const unsigned char>(
        msg._data + COMMAND_LENGTH + 1, msg._length - (COMMAND_LENGTH + 1));
    if (std::string(dataView.begin(), dataView.end()) != req.hash) {
      std::println("Hash is not the same");
      co_await FSCommunicator::getCommunicator().sendErrorMessage(
          this->_fd, id, "Hash is not the same");
      co_return false;
    }
  }
  co_await FSCommunicator::getCommunicator().sendReply(this->_fd, id,
                                                       "Hash is the same");
  co_return true;
}
FSCommunicator::Task<std::optional<std::string>>
FSServer::Connection::finalizeDownload(const LListPtr<Request> &node,
                                       DiskFile &&file,
                                       const uint32_t id) noexcept {
  for (auto &req : node->_data) {
    if (req.id == id) {
      req.file = std::move(file);
      if (!co_await confirmFile(req, id))
        co_return "Unable to confirm file";

      req.complete = true;
      co_return std::nullopt;
    }
  }
  co_return "Unable to find request";
}
FSCommunicator::DetachedTask
FSServer::Connection::receiveFile(const uint64_t nodeId,
                                  const uint32_t id) noexcept {

  uint32_t _id = id;
  DiskFile file;
  while (!this->error()) {
    if (StringOpt sslOpt =
            co_await FSCommunicator::getCommunicator().readSocket(this->_fd,
                                                                  _id);
        !sslOpt.has_value()) {
      this->_error.store(true);
      FSServer::Callbacks::removeNode(nodeId);
      co_return;
    } else {
      SSLString ssl = std::move(sslOpt.value());
      const std::span<const unsigned char> view{ssl._data, ssl._length};
      if (view.size() < 3) {
        std::println("Invalid data packet");
        FSServer::Callbacks::removeNode(nodeId);
        co_return;
      }
      switch (FSStrCode(std::string_view((char *)view.data(), 3))) {
      case OK:
        if (auto nodeOpt = FSServer::Callbacks::getNode(nodeId);
            !nodeOpt.has_value()) {
          std::println("Can't find node associated with client");
          FSServer::Callbacks::removeNode(nodeId);
          co_return;
        } else {
          std::println("Finished downloading");
          LListPtr<Request> node = nodeOpt.value();
          if (const auto valOpt =
                  co_await this->finalizeDownload(node, std::move(file), id);
              valOpt.has_value()) {
            std::println("{}", valOpt.value());
            FSServer::Callbacks::removeNode(nodeId);
            co_return;
          }
          FSServer::Callbacks::processTransactions();
          co_return;
        }
        break;
      case DATA:
        if (!file.write(view.subspan(3))) {
          std::println("Unable to write to temporary file");
          FSServer::Callbacks::removeNode(nodeId);
          co_return;
        }
        break;
      default:
        std::println("Invalid packet");
        FSServer::Callbacks::removeNode(nodeId);
        co_return;
        break;
      }
    }
  }
}

std::optional<std::string>
FSServer::commitDeleteTransaction(const LListPtr<Request> &node) noexcept {

  if (const auto current = Node::getHeadFile(); !current.has_value()) {
    return std::string("Unable to get current head file");
  } else {
    std::array<char, 64> arr;
    memcpy(arr.data(), current.value().data(), 64);
    LTree tree = LTree(arr, "/FreeSync", true);
    for (const auto &req : node->_data)
      if (const auto result = tree.removeFile(req.fsPath); !result.has_value())
        return std::string("Error when adding file:" +
                           std::string(result.error()));

    if (!tree.commit())
      return std::string("Unable to commit transaction");
  }
  return std::nullopt;
}
std::optional<std::string>
FSServer::commitAddTransaction(const LListPtr<Request> &node) noexcept {

  if (const auto current = Node::getHeadFile(); !current.has_value()) {
    return std::string("Unable to get current head file");
  } else {
    std::array<char, 64> arr;
    memcpy(arr.data(), current.value().data(), 64);
    LTree tree = LTree(arr, "/FreeSync", true);
    for (const auto &req : node->_data) {
      if (const auto result = tree.addCompressedFile(
              req.file.toSpan(), req.fsPath, req.isExecutable, req.hash);
          !result.has_value())
        return std::string("Error when adding file:" +
                           std::string(result.error()));
    }

    if (!tree.commit())
      return std::string("Unable to commit transaction");
  }
  return std::nullopt;
}
void FSServer::processTransactions() noexcept {

  static std::mutex mutex{};

  if (std::unique_lock<std::mutex> lock(mutex, std::defer_lock);
      lock.try_lock()) {

    std::println("Processing transactions");
    std::vector<uint64_t> completedTransactions = {};

    for (const auto &node : this->_list) {
      bool ready = true;
      for (const auto &req : node->_data)
        ready &= req.complete;

      if (!ready)
        break;
      std::println("Transaction completed");

      completedTransactions.emplace_back(this->_list.getId(node).value());
      switch (node->_data[0].type) {
      case Request::ADD:
        if (const auto valOpt = this->commitAddTransaction(node);
            valOpt.has_value())
          std::println("Error completing add transaction:{}", valOpt.value());
        break;
      case Request::DELETE:
        if (const auto valOpt = this->commitDeleteTransaction(node);
            valOpt.has_value())
          std::println("Error completing delete transaction:{}",
                       valOpt.value());
        break;
      }
    }

    for (const auto &nodeId : completedTransactions)
      this->_list.removeNode(nodeId);
  }
}

FSCommunicator::DetachedTask
FSServer::Connection::run(std::shared_ptr<Connection> self) noexcept {

  if (self->error()) [[unlikely]] {
    self->_busy.store(false);
    co_return;
  }
  uint32_t id = 0;
  if (StringOpt commandOpt =
          co_await FSCommunicator::getCommunicator().readSocket(self->_fd, id);
      !commandOpt.has_value()) [[unlikely]] {
    self->_error.store(true);
    self->_busy.store(false);
    co_return;
  } else {
    self->_busy.store(false);
    FSServer::Connection::interpretCommand(self, std::move(commandOpt.value()),
                                           id);
    FSCommunicator::getCommunicator().erase(id);
  }
  self->_busy.store(false);
}
