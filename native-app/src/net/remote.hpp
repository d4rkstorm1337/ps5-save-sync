// PS5 File Explorer - network shares (FTP / Samba SMB2) registry and API.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace hui::remote
{
enum class Protocol : std::uint8_t
{
    ftp,
    smb,
};

struct Config
{
    Protocol protocol = Protocol::ftp;
    std::string id; // stable URI key, e.g. "ftp1"
    std::string name;
    std::string host;
    int port = 0;
    std::string user;
    std::string password;
    std::string domain;
    std::string share; // SMB share name
    std::string path;  // FTP initial directory (default "/")
};

struct RemoteEntry
{
    std::string name;
    bool dir = false;
    std::uint64_t size = 0;
    std::int64_t mtime = 0;
};

struct RemoteStat
{
    bool dir = false;
    std::uint64_t size = 0;
    std::int64_t mtime = 0;
};

class Reader
{
  public:
    virtual ~Reader() = default;
    // Returns bytes read (>0), 0 on EOF, -1 on error.
    virtual long read(void *buffer, std::size_t size) = 0;
    virtual const std::string &error() const = 0;
};

class Writer
{
  public:
    virtual ~Writer() = default;
    virtual bool write(const void *data, std::size_t size) = 0;
    virtual bool finish() = 0;
    virtual const std::string &error() const = 0;
};

std::string config_file_path();
void reload();
const std::vector<Config> &configs();
const Config *find(const std::string &id);
bool add_config(Config &config, std::string &error);
bool remove_config(const std::string &id, std::string &error);

std::string root_uri(const Config &config);
bool is_remote_uri(const std::string &path);
bool parse_uri(const std::string &path, Config &config, std::string &rel);
int default_port(Protocol protocol);

bool list_dir(const Config &config, const std::string &rel, std::vector<RemoteEntry> &out,
              std::string &error);
bool stat(const Config &config, const std::string &rel, RemoteStat &out, std::string &error);
bool make_dir(const Config &config, const std::string &rel, std::string &error);
bool remove_file(const Config &config, const std::string &rel, std::string &error);
bool remove_dir(const Config &config, const std::string &rel, std::string &error);
bool rename_path(const Config &config, const std::string &from_rel, const std::string &to_rel,
                 std::string &error);
std::unique_ptr<Reader> open_read(const Config &config, const std::string &rel,
                                  std::string &error);
std::unique_ptr<Writer> open_write(const Config &config, const std::string &rel,
                                   std::string &error);

// Closes the protocol sessions cached for the calling thread.
void cleanup_thread();
} // namespace hui::remote
