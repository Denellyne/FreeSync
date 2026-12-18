#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
struct SSLString;

using StringOpt = std::optional<SSLString>;
#define PORT 20230
#define FSMANAGER_PORT 20231
#define BUFFER_SIZE 512
#define VALIDATION_LENGTH 48
#define COMMAND_LENGTH 3
#define PUBKEY_PATH "/.local/share/freesync/certs/pub.pem"
#define PKEY_PATH "/.local/share/freesync/certs/priv.pem"
#define CLIENTS_CERTS_PATH "/.local/share/freesync/clients/"
#define FSMANAGER_PACKET (64L * 1024L)

enum FSCode : uint16_t {
  ERR = 100,  // Generic Error command followed by reason
  QUIT = 101, // Generic close connection command
  PING = 102, // Generic heartbeat command
  OK = 200,   // Generic OK Command may contain message
  LIST = 201, // Start of list of current directory
  AESK = 202, // Gives the AES-256 key to the other User
  // INV = 203,  // Invalidates the aes encryption
  DATA = 204, // The packet is a data packet and not a command
  ITER = 205, // Start of list of current directory
  AUTH = 300, // Asks for Public Key of Client
  RETR = 301, // Asks to download file in current directory, RETR file.txt
  STRU = 302, // Asks to store file in current directory, STRU file.txt
  DEL = 303,  // Asks to delete file
  ATTR = 304, // Asks the attributes of a specific file
  AES = 305,  // Asks the User to generate a new AES key to be used for the
              // session, either after a set ammount of times the key is used or
              // for a transfer, there only exists one AES key at a time
  MOV = 306,  // Moves the file to a new Path
  HASH = 307, // Asks the hash of a specific file
  // PUBK = 306, // Sends the public key

};
// constexpr std::string FSCodeStr(const FSCode code) noexcept {
//
//   if (code == OK)
//     return "OK";
//   else if (code == QUIT)
//     return "QUIT";
//   else if (code == LIST)
//     return "LIST";
//   else if (code == AESK)
//     return "AESK";
//   else if (code == INV)
//     return "INV";
//   else if (code == AUTH)
//     return "AUTH";
//   else if (code == RETR)
//     return "RETR";
//   else if (code == STRU)
//     return "STRU";
//   else if (code == DEL)
//     return "DEL";
//   else if (code == ATTR)
//     return "ATTR";
//   else if (code == AES)
//     return "AES";
//   else if (code == DATA)
//     return "DATA";
//   else if (code == MOV)
//     return "MOV";
//   // else if (code == PUBK)
//   //   return "PUBK";
//
//   return "ERR";
// }

constexpr FSCode FSStrCode(const std::string_view command) noexcept {
  if (command.length() < 3 || (command.length() > 3 && command[3] != ' '))
    return ERR;

  const std::string_view code = command.substr(0, command.find_first_of(' '));
  if (code == "200")
    return OK;
  if (code == "101")
    return QUIT;
  if (code == "102")
    return PING;
  if (code == "201")
    return LIST;
  if (code == "202")
    return AESK;
  // if (code == "203")
  //   return INV;
  if (code == "204")
    return DATA;
  if (code == "205")
    return ITER;
  if (code == "300")
    return AUTH;
  if (code == "301")
    return RETR;
  if (code == "302")
    return STRU;
  if (code == "303")
    return DEL;
  if (code == "304")
    return ATTR;
  if (code == "305")
    return AES;
  if (code == "306")
    return MOV;
  if (code == "307")
    return HASH;

  return ERR;
}

constexpr std::string FSCodeStr(const FSCode code) noexcept {
  return std::to_string(code);
}
