#include "FSClientI.h"
#include "../../Compressor/Compressor.h"
#include "../../Node/Node.h"
#include "FSCommunicator/FSCommunicator.h"

FSCommunicator::Task<bool> FSClientI::connect() noexcept {
  if (co_await this->checkConnection())
    co_return true;

  if (this->_fd >= 0)
    close(this->_fd);

  this->_fd = socket(AF_INET, SOCK_STREAM, 0);
  if (this->_fd < 0) [[unlikely]] {
    std::println("Creating the socket failed {}", this->_fd);
    co_return false;
  }

  const int connStatus = ::connect(
      this->_fd, reinterpret_cast<struct sockaddr *>(&this->_serverAddr),
      sizeof(this->_serverAddr));
  if (connStatus < 0) [[unlikely]] {
    std::println("There was an error making a connection to the server {}",
                 connStatus);
    co_return false;
  }
  co_return FSCommunicator::getCommunicator().init(this->_fd);
}

FSCommunicator::Task<bool> FSClientI::checkConnection() noexcept {
  if (this->_fd < 0) [[unlikely]]
    co_return false;
  SSLString packet = SSLString(FSCodeStr(PING));

  co_return co_await FSCommunicator::getCommunicator().writeSocket(
      this->_fd, this->_ids.fetch_add(1), std::move(packet));
}

FSCommunicator::Task<bool> FSClientI::issueCommand(SSLString &&command,
                                                   const uint32_t id) noexcept {
  // return this->writeToSocketAES(this->_fd, id, command);

  co_return co_await FSCommunicator::getCommunicator().writeSocket(
      this->_fd, id, std::move(command));
}
FSCommunicator::Task<bool> FSClientI::issueNewCommand(SSLString &&command,
                                                      uint32_t &id) noexcept {
  id = this->_ids.fetch_add(1);
  co_return co_await FSCommunicator::getCommunicator().writeSocket(
      this->_fd, id, std::move(command));
}

FSCommunicator::Task<StringOpt>
FSClientI::issueCommandRead(SSLString &&command) noexcept {
  uint32_t id = 0;
  if (const bool res = co_await issueNewCommand(std::move(command), id); !res)
      [[unlikely]]
    co_return std::nullopt;

  co_return co_await FSCommunicator::getCommunicator().readSocket(this->_fd,
                                                                  id);
}
FSCommunicator::Task<bool>
FSClientI::finishDownload(DiskFile &&file, const std::string_view outPath,
                          uint32_t id) noexcept {

  if (StringOpt msgOpt =
          co_await FSCommunicator::getCommunicator().readSocket(this->_fd, id);
      !msgOpt.has_value()) {
    std::println("Unable to get the server hash, closing connection");
    co_return false;
  } else {
    if (!file)
      co_return false;
    const SSLString msg = std::move(msgOpt.value());
    file = decompressData(file.toSpan());
    if (!file) {
      std::println("Unable to decompress file");
      co_return false;
    }
    const std::string hash = Node::hash(file.toSpan());
    if (msg._length != hash.size()) {
      std::println("Message has different length than our hash");
      co_return false;
    }
    std::span<const unsigned char> dataView =
        std::span<const unsigned char>(msg._data, msg._length);
    if (std::string(dataView.begin(), dataView.end()) != hash) {
      std::println("Hash is not the same");
      co_return false;
    }

    DiskFile out(outPath, true);
    if (!out)
      std::println("Unable to create file: {} {}", std::strerror(errno),
                   out.getFilePath());

    co_return out.write(file.toSpan());
  }
  std::println("Finished receiving file");
  co_return true;
}

FSCommunicator::Task<bool>
FSClientI::downloadFile(const std::string_view outPath, uint32_t id) noexcept {
  DiskFile file;
  if (!file)
    std::println("Unable to create file: {} {}", std::strerror(errno),
                 file.getFilePath());

  while (true) {
    if (StringOpt sslOpt =
            co_await FSCommunicator::getCommunicator().readSocket(this->_fd,
                                                                  id);
        !sslOpt.has_value()) {
      std::println("Unable to read from server");
      co_return false;
    } else {
      SSLString ssl = std::move(sslOpt.value());
      const std::span<const unsigned char> view{ssl._data, ssl._length};
      if (view.size() < 3) {
        std::println("Buffer is too small, an error occured");
        // ????
        continue;
      }

      if (FSStrCode(std::string_view((char *)view.data(), 3)) == FSCode::OK)
        co_return co_await this->finishDownload(std::move(file), outPath, id);
      else if (FSStrCode(std::string_view((char *)view.data(), 3)) ==
               FSCode::ERR) {
        const std::string err = std::string(view.begin() + 3, view.end());
        std::println("Error from server:{}", err);
        co_return false;
      } else if (FSStrCode(std::string_view((char *)view.data(), 3)) ==
                     FSCode::DATA &&
                 file && !file.write(view.subspan(3))) {
        std::println("Unable to write to temporary file");
        co_return false;
      }
    }
  }
}

// bool FSClientI::invalidateAES() noexcept {
//   assert(this->_aes);
//   const SSLString packet = FSClientI::generatePacket(INV,
//   this->_aes->getKey()); std::println("Packet generated"); if
//   (!this->writeToSocketAES(this->_fd, packet)) {
//     std::println("Unable to write AESKey to server");
//     return false;
//   }
//   return true;
// }
