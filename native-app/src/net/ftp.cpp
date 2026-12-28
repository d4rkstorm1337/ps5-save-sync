// PS5 File Explorer - FTP client (RFC 959 passive mode, MLSD with LIST fallback).
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/net_util.hpp"
#include "core/lang.hpp"
#include "net/remote_internal.hpp"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <pthread.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace hui::remote::detail
{
namespace
{
const char *ftp_prefix()
{
    return lang::t("FTP : ", "FTP: ");
}

struct FtpConn
{
    int fd = -1;
    bool broken = false;
    std::string key;
    std::string pending;
    ~FtpConn()
    {
        if (fd >= 0)
            ::close(fd);
    }
};

using FtpCacheMap = std::unordered_map<std::string, std::unique_ptr<FtpConn>>;
pthread_key_t g_ftp_cache_key;
pthread_once_t g_ftp_cache_once = PTHREAD_ONCE_INIT;

void destroy_ftp_cache(void *pointer)
{
    delete static_cast<FtpCacheMap *>(pointer);
}

void create_ftp_cache_key()
{
    (void)pthread_key_create(&g_ftp_cache_key, destroy_ftp_cache);
}

FtpCacheMap &ftp_cache()
{
    (void)pthread_once(&g_ftp_cache_once, create_ftp_cache_key);
    auto *cache = static_cast<FtpCacheMap *>(pthread_getspecific(g_ftp_cache_key));
    if (cache == nullptr)
    {
        cache = new FtpCacheMap();
        (void)pthread_setspecific(g_ftp_cache_key, cache);
    }
    return *cache;
}

std::string connection_key(const Config &config)
{
    return config.id + "|" + config.host + "|" + std::to_string(config.port) + "|" +
           config.user + "|" + config.password + "|" + config.path;
}

std::string trim_text(const std::string &value)
{
    std::size_t start = 0;
    while (start < value.size() &&
           (value[start] == ' ' || value[start] == '\t' || value[start] == '\r'))
        ++start;
    std::size_t end = value.size();
    while (end > start &&
           (value[end - 1] == ' ' || value[end - 1] == '\t' || value[end - 1] == '\r'))
        --end;
    return value.substr(start, end - start);
}

bool valid_remote_name_path(const std::string &rel, std::string &error)
{
    if (rel.find('\r') != std::string::npos || rel.find('\n') != std::string::npos)
    {
        error = lang::t("Nom de fichier invalide pour FTP", "Invalid file name for FTP");
        return false;
    }
    return true;
}

std::string ftp_abs(const Config &config, const std::string &rel)
{
    std::string base = config.path.empty() ? "/" : config.path;
    if (base.front() != '/')
        base.insert(base.begin(), '/');
    while (base.size() > 1 && base.back() == '/')
        base.pop_back();
    if (rel.empty() || rel == "/")
        return base;
    const std::string tail = rel.front() == '/' ? rel : "/" + rel;
    if (base == "/")
        return tail;
    return base + tail;
}

bool read_line(FtpConn &conn, std::string &line, std::string &error)
{
    for (;;)
    {
        const std::size_t newline = conn.pending.find('\n');
        if (newline != std::string::npos)
        {
            line = conn.pending.substr(0, newline);
            conn.pending.erase(0, newline + 1);
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            return true;
        }
        if (conn.pending.size() > 16384)
        {
            error = lang::t("FTP : réponse trop longue", "FTP: response too long");
            conn.broken = true;
            return false;
        }
        char buffer[2048];
        std::string recv_error;
        const long got = net::recv_some(conn.fd, buffer, sizeof(buffer), recv_error);
        if (got < 0)
        {
            error = ftp_prefix() + recv_error;
            conn.broken = true;
            return false;
        }
        if (got == 0)
        {
            error = lang::t("FTP : connexion fermée par le serveur", "FTP: connection closed by the server");
            conn.broken = true;
            return false;
        }
        conn.pending.append(buffer, static_cast<std::size_t>(got));
    }
}

bool read_reply_only(FtpConn &conn, int &code, std::string &text, std::string &error);

bool send_command(FtpConn &conn, const std::string &command, int &code, std::string &text,
                  std::string &error)
{
    const std::string line = command + "\r\n";
    if (!net::send_all(conn.fd, line.data(), line.size(), error))
    {
        error = ftp_prefix() + error;
        conn.broken = true;
        return false;
    }
    std::string first;
    if (!read_line(conn, first, error))
        return false;
    if (first.size() < 3 || first[0] < '0' || first[0] > '9' || first[1] < '0' ||
        first[1] > '9' || first[2] < '0' || first[2] > '9')
    {
        error = lang::t("FTP : réponse illisible (", "FTP: unreadable response (") + first + ")";
        conn.broken = true;
        return false;
    }
    code = (first[0] - '0') * 100 + (first[1] - '0') * 10 + (first[2] - '0');
    text = first.size() > 4 ? first.substr(4) : std::string();
    if (first.size() > 3 && first[3] == '-')
    {
        const std::string prefix = first.substr(0, 3) + " ";
        for (;;)
        {
            std::string next;
            if (!read_line(conn, next, error))
                return false;
            if (next.rfind(prefix, 0) == 0)
            {
                text = next.size() > 4 ? next.substr(4) : std::string();
                break;
            }
            if (next.size() >= 4 && next[3] == ' ')
                text += "\n" + (next.size() > 4 ? next.substr(4) : std::string());
        }
    }
    return true;
}

bool login(FtpConn &conn, const Config &config, std::string &error)
{
    std::string text;
    int code = 0;
    if (!read_reply_only(conn, code, text, error))
        return false;
    if (code != 220 && code != 120)
    {
        error = lang::t("FTP : accueil refusé (", "FTP: greeting refused (") + std::to_string(code) + " " + text + ")";
        return false;
    }
    const std::string user = config.user.empty() ? "anonymous" : config.user;
    if (!send_command(conn, "USER " + user, code, text, error))
        return false;
    if (code == 331 || code == 332)
    {
        if (!send_command(conn, "PASS " + config.password, code, text, error))
            return false;
    }
    if (code != 230 && code != 202)
    {
        error = lang::t("FTP : connexion refusée (", "FTP: connection refused (") + std::to_string(code) + " " + text + ")";
        return false;
    }
    const std::string base = ftp_abs(config, "/");
    if (base != "/")
    {
        if (!send_command(conn, "CWD " + base, code, text, error))
            return false;
        if (code != 250)
        {
            error = lang::t("FTP : répertoire initial inaccessible (", "FTP: initial folder unavailable (") + text + ")";
            return false;
        }
    }
    if (!send_command(conn, "TYPE I", code, text, error))
        return false;
    if (code != 200 && code != 250)
    {
        error = lang::t("FTP : mode binaire refusé (", "FTP: binary mode refused (") + text + ")";
        return false;
    }
    return true;
}

FtpConn *ftp_get(const Config &config, std::string &error)
{
    auto &cache = ftp_cache();
    const std::string key = connection_key(config);
    auto known = cache.find(key);
    if (known != cache.end())
    {
        if (!known->second->broken && known->second->fd >= 0)
            return known->second.get();
        cache.erase(known);
    }
    net::ensure_network();
    auto fresh = std::make_unique<FtpConn>();
    fresh->key = key;
    const int port = config.port > 0 ? config.port : 21;
    std::string connect_error;
    fresh->fd = net::connect_tcp(config.host, port, 12, connect_error);
    if (fresh->fd < 0)
    {
        error = lang::ts("FTP ", "FTP ") + config.host +
                (lang::french() ? " : " : ": ") + connect_error;
        return nullptr;
    }
    if (!login(*fresh, config, error))
        return nullptr;
    FtpConn *result = fresh.get();
    cache.emplace(key, std::move(fresh));
    return result;
}

void ftp_drop(FtpConn *conn)
{
    if (conn == nullptr)
        return;
    auto &cache = ftp_cache();
    for (auto it = cache.begin(); it != cache.end(); ++it)
    {
        if (it->second.get() == conn)
        {
            cache.erase(it);
            return;
        }
    }
}

template <typename Function>
bool with_connection(const Config &config, std::string &error, Function &&function)
{
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        error.clear();
        FtpConn *conn = ftp_get(config, error);
        if (conn == nullptr)
            return false;
        if (function(*conn, error))
            return true;
        if (!conn->broken)
            return false;
        ftp_drop(conn);
    }
    return false;
}

bool parse_pasv_reply(const std::string &text, std::string &host, int &port)
{
    int numbers[6] = {0, 0, 0, 0, 0, 0};
    std::size_t at = 0;
    int found = 0;
    while (at < text.size() && found < 6)
    {
        if (text[at] < '0' || text[at] > '9')
        {
            ++at;
            continue;
        }
        int value = 0;
        while (at < text.size() && text[at] >= '0' && text[at] <= '9')
        {
            value = value * 10 + (text[at] - '0');
            if (value > 65535)
                return false;
            ++at;
        }
        numbers[found++] = value;
        if (found < 6)
        {
            if (at >= text.size() || text[at] != ',')
                return false;
            ++at;
        }
    }
    if (found != 6)
        return false;
    char ip[64];
    std::snprintf(ip, sizeof(ip), "%d.%d.%d.%d", numbers[0], numbers[1], numbers[2],
                  numbers[3]);
    host = ip;
    port = numbers[4] * 256 + numbers[5];
    return port > 0 && port <= 65535;
}

bool open_data_socket(FtpConn &conn, const Config &config, int &data_fd, std::string &error)
{
    int code = 0;
    std::string text;
    if (!send_command(conn, "PASV", code, text, error))
        return false;
    std::string host;
    int port = 0;
    if (code == 227 && parse_pasv_reply(text, host, port))
    {
        std::uint32_t parsed = 0;
        if (!net::parse_ipv4(host, parsed) || host == "0.0.0.0")
            host = config.host;
        std::string connect_error;
        data_fd = net::connect_tcp(host, port, 12, connect_error);
        if (data_fd < 0)
        {
            error = lang::t("FTP : canal de données (", "FTP: data channel (") + connect_error + ")";
            return false;
        }
        return true;
    }
    if (!send_command(conn, "EPSV", code, text, error))
        return false;
    if (code != 229)
    {
        error = lang::t("FTP : mode passif refusé (", "FTP: passive mode refused (") + text + ")";
        return false;
    }
    const std::size_t marker = text.find("|||");
    if (marker == std::string::npos)
    {
        error = lang::t("FTP : réponse EPSV illisible", "FTP: unreadable EPSV response");
        return false;
    }
    const std::size_t end = text.find('|', marker + 3);
    if (end == std::string::npos)
    {
        error = lang::t("FTP : réponse EPSV illisible", "FTP: unreadable EPSV response");
        return false;
    }
    port = std::atoi(text.substr(marker + 3, end - marker - 3).c_str());
    std::string connect_error;
    data_fd = net::connect_tcp(config.host, port, 12, connect_error);
    if (data_fd < 0)
    {
        error = lang::t("FTP : canal de données (", "FTP: data channel (") + connect_error + ")";
        return false;
    }
    return true;
}

bool begin_transfer(const Config &config, FtpConn &conn, const std::string &verb,
                    const std::string &rel, int &data_fd, std::string &error)
{
    if (!valid_remote_name_path(rel, error))
        return false;
    std::string path_error;
    data_fd = -1;
    if (!open_data_socket(conn, config, data_fd, path_error))
    {
        error = path_error;
        return false;
    }
    int code = 0;
    std::string text;
    if (!send_command(conn, verb + " " + ftp_abs(config, rel), code, text, error))
    {
        ::close(data_fd);
        data_fd = -1;
        return false;
    }
    if (code != 150 && code != 125)
    {
        error = ftp_prefix() + text;
        ::close(data_fd);
        data_fd = -1;
        return false;
    }
    return true;
}

bool read_reply_only(FtpConn &conn, int &code, std::string &text, std::string &error)
{
    std::string first;
    if (!read_line(conn, first, error))
        return false;
    if (first.size() < 3 || first[0] < '0' || first[0] > '9' || first[1] < '0' ||
        first[1] > '9' || first[2] < '0' || first[2] > '9')
    {
        error = lang::t("FTP : réponse illisible (", "FTP: unreadable response (") + first + ")";
        conn.broken = true;
        return false;
    }
    code = (first[0] - '0') * 100 + (first[1] - '0') * 10 + (first[2] - '0');
    text = first.size() > 4 ? first.substr(4) : std::string();
    if (first.size() > 3 && first[3] == '-')
    {
        const std::string prefix = first.substr(0, 3) + " ";
        for (;;)
        {
            std::string next;
            if (!read_line(conn, next, error))
                return false;
            if (next.rfind(prefix, 0) == 0)
            {
                text = next.size() > 4 ? next.substr(4) : std::string();
                break;
            }
            if (next.size() >= 4 && next[3] == ' ')
                text += "\n" + (next.size() > 4 ? next.substr(4) : std::string());
        }
    }
    return true;
}

std::int64_t days_from_civil(int year, int month, int day)
{
    year -= month <= 2 ? 1 : 0;
    const int era = (year >= 0 ? year : year - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(year - era * 400);
    const unsigned doy =
        static_cast<unsigned>((153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1);
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<std::int64_t>(era) * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

bool parse_timestamp(const std::string &value, std::int64_t &out)
{
    if (value.size() < 14)
        return false;
    for (int i = 0; i < 14; ++i)
        if (value[static_cast<std::size_t>(i)] < '0' || value[static_cast<std::size_t>(i)] > '9')
            return false;
    const int year = std::atoi(value.substr(0, 4).c_str());
    const int month = std::atoi(value.substr(4, 2).c_str());
    const int day = std::atoi(value.substr(6, 2).c_str());
    const int hour = std::atoi(value.substr(8, 2).c_str());
    const int minute = std::atoi(value.substr(10, 2).c_str());
    const int second = std::atoi(value.substr(12, 2).c_str());
    if (month < 1 || month > 12 || day < 1 || day > 31)
        return false;
    out = days_from_civil(year, month, day) * 86400 + hour * 3600 + minute * 60 + second;
    return true;
}

bool parse_mlsd(const std::string &data, std::vector<RemoteEntry> &out)
{
    bool saw_any = false;
    std::size_t at = 0;
    while (at < data.size())
    {
        std::size_t end = data.find('\n', at);
        if (end == std::string::npos)
            end = data.size();
        std::string line = data.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        const std::size_t space = line.find(' ');
        if (space == std::string::npos)
            continue;
        const std::string facts = line.substr(0, space);
        const std::string name = line.substr(space + 1);
        if (name.empty() || name == "." || name == "..")
            continue;
        bool dir = false;
        bool skip = false;
        std::uint64_t size = 0;
        std::int64_t mtime = 0;
        std::size_t pos = 0;
        while (pos < facts.size())
        {
            const std::size_t semi = facts.find(';', pos);
            const std::string fact =
                facts.substr(pos, semi == std::string::npos ? std::string::npos : semi - pos);
            pos = semi == std::string::npos ? facts.size() : semi + 1;
            const std::size_t equals = fact.find('=');
            if (equals == std::string::npos)
                continue;
            const std::string key = fact.substr(0, equals);
            const std::string value = fact.substr(equals + 1);
            if (key == "type")
            {
                if (value == "dir")
                    dir = true;
                else if (value == "cdir" || value == "pdir")
                    skip = true;
                else
                    dir = false;
            }
            else if (key == "size")
            {
                size = std::strtoull(value.c_str(), nullptr, 10);
            }
            else if (key == "modify")
            {
                (void)parse_timestamp(value, mtime);
            }
            saw_any = true;
        }
        if (skip)
            continue;
        RemoteEntry entry;
        entry.name = name;
        entry.dir = dir;
        entry.size = size;
        entry.mtime = mtime;
        out.push_back(std::move(entry));
    }
    return saw_any;
}

void parse_list_line(const std::string &line, std::vector<RemoteEntry> &out)
{
    if (line.size() < 11 || line.rfind("total ", 0) == 0)
        return;
    const char kind = line[0];
    if (kind != '-' && kind != 'd' && kind != 'l')
        return;
    if (kind == 'l')
        return;
    std::vector<std::string> tokens;
    std::size_t at = 0;
    for (int i = 0; i < 8; ++i)
    {
        while (at < line.size() && (line[at] == ' ' || line[at] == '\t'))
            ++at;
        if (at >= line.size())
            return;
        const std::size_t start = at;
        while (at < line.size() && line[at] != ' ' && line[at] != '\t')
            ++at;
        tokens.push_back(line.substr(start, at - start));
    }
    while (at < line.size() && (line[at] == ' ' || line[at] == '\t'))
        ++at;
    std::string name = trim_text(line.substr(at));
    if (name.empty() || name == "." || name == "..")
        return;
    RemoteEntry entry;
    entry.name = name;
    entry.dir = kind == 'd';
    entry.size = entry.dir ? 0 : std::strtoull(tokens[4].c_str(), nullptr, 10);
    (void)tokens;
    out.push_back(std::move(entry));
}

enum class ListStatus : std::uint8_t
{
    ok,
    unsupported,
    failed,
};

ListStatus fetch_listing(FtpConn &conn, const Config &config, const std::string &verb,
                         const std::string &rel, std::string &data, std::string &error)
{
    data.clear();
    if (!valid_remote_name_path(rel, error))
        return ListStatus::failed;
    int data_fd = -1;
    std::string open_error;
    if (!open_data_socket(conn, config, data_fd, open_error))
    {
        error = open_error;
        return ListStatus::failed;
    }
    int code = 0;
    std::string text;
    if (!send_command(conn, verb + " " + ftp_abs(config, rel), code, text, error))
    {
        ::close(data_fd);
        return ListStatus::failed;
    }
    if (code != 150 && code != 125)
    {
        ::close(data_fd);
        if (code == 500 || code == 501 || code == 502 || code == 504)
            return ListStatus::unsupported;
        error = ftp_prefix() + text;
        return ListStatus::failed;
    }
    char buffer[8192];
    for (;;)
    {
        std::string recv_error;
        const long got = net::recv_some(data_fd, buffer, sizeof(buffer), recv_error);
        if (got < 0)
        {
            ::close(data_fd);
            error = ftp_prefix() + recv_error;
            conn.broken = true;
            return ListStatus::failed;
        }
        if (got == 0)
            break;
        data.append(buffer, static_cast<std::size_t>(got));
    }
    ::close(data_fd);
    if (!read_reply_only(conn, code, text, error))
        return ListStatus::failed;
    if (code != 226 && code != 250)
    {
        error = ftp_prefix() + text;
        return ListStatus::failed;
    }
    return ListStatus::ok;
}

class FtpReader final : public Reader
{
  public:
    FtpReader(Config config, std::string rel)
        : config_(std::move(config)), rel_(std::move(rel))
    {
    }
    ~FtpReader() override
    {
        if (active_)
        {
            if (data_fd_ >= 0)
                ::close(data_fd_);
            data_fd_ = -1;
            if (conn_ != nullptr)
                conn_->broken = true;
            active_ = false;
        }
    }
    bool start(std::string &error)
    {
        for (int attempt = 0; attempt < 2; ++attempt)
        {
            error.clear();
            conn_ = ftp_get(config_, error);
            if (conn_ == nullptr)
                return false;
            if (begin_transfer(config_, *conn_, "RETR", rel_, data_fd_, error))
            {
                active_ = true;
                return true;
            }
            if (!conn_->broken)
                return false;
            ftp_drop(conn_);
            conn_ = nullptr;
        }
        return false;
    }
    long read(void *buffer, std::size_t size) override
    {
        if (!active_)
            return done_ ? 0 : -1;
        std::string recv_error;
        const long got = net::recv_some(data_fd_, buffer, size, recv_error);
        if (got < 0)
        {
            error_ = ftp_prefix() + recv_error;
            fail();
            return -1;
        }
        if (got == 0)
        {
            finish();
            return error_.empty() ? 0 : -1;
        }
        return got;
    }
    const std::string &error() const override
    {
        return error_;
    }

  private:
    void finish()
    {
        if (data_fd_ >= 0)
        {
            ::close(data_fd_);
            data_fd_ = -1;
        }
        active_ = false;
        done_ = true;
        int code = 0;
        std::string text;
        if (conn_ == nullptr || !read_reply_only(*conn_, code, text, error_))
            return;
        if (code != 226 && code != 250)
            error_ = ftp_prefix() + text;
    }
    void fail()
    {
        if (data_fd_ >= 0)
        {
            ::close(data_fd_);
            data_fd_ = -1;
        }
        if (conn_ != nullptr)
            conn_->broken = true;
        active_ = false;
        done_ = true;
    }
    Config config_;
    std::string rel_;
    FtpConn *conn_ = nullptr;
    int data_fd_ = -1;
    bool active_ = false;
    bool done_ = false;
    std::string error_;
};

class FtpWriter final : public Writer
{
  public:
    FtpWriter(Config config, std::string rel) : config_(std::move(config)), rel_(std::move(rel))
    {
    }
    ~FtpWriter() override
    {
        if (active_)
        {
            if (data_fd_ >= 0)
                ::close(data_fd_);
            data_fd_ = -1;
            if (conn_ != nullptr)
                conn_->broken = true;
            active_ = false;
        }
    }
    bool start(std::string &error)
    {
        for (int attempt = 0; attempt < 2; ++attempt)
        {
            error.clear();
            conn_ = ftp_get(config_, error);
            if (conn_ == nullptr)
                return false;
            if (begin_transfer(config_, *conn_, "STOR", rel_, data_fd_, error))
            {
                active_ = true;
                return true;
            }
            if (!conn_->broken)
                return false;
            ftp_drop(conn_);
            conn_ = nullptr;
        }
        return false;
    }
    bool write(const void *data, std::size_t size) override
    {
        if (!active_)
            return false;
        std::string send_error;
        if (!net::send_all(data_fd_, data, size, send_error))
        {
            error_ = ftp_prefix() + send_error;
            if (data_fd_ >= 0)
                ::close(data_fd_);
            data_fd_ = -1;
            if (conn_ != nullptr)
                conn_->broken = true;
            active_ = false;
            return false;
        }
        return true;
    }
    bool finish() override
    {
        if (!active_)
            return false;
        if (data_fd_ >= 0)
        {
            ::close(data_fd_);
            data_fd_ = -1;
        }
        active_ = false;
        done_ = true;
        if (conn_ == nullptr)
            return false;
        int code = 0;
        std::string text;
        if (!read_reply_only(*conn_, code, text, error_))
            return false;
        if (code != 226 && code != 250)
        {
            error_ = ftp_prefix() + text;
            return false;
        }
        return true;
    }
    const std::string &error() const override
    {
        return error_;
    }

  private:
    Config config_;
    std::string rel_;
    FtpConn *conn_ = nullptr;
    int data_fd_ = -1;
    bool active_ = false;
    bool done_ = false;
    std::string error_;
};

bool simple_command(const Config &config, const std::string &rel, const std::string &verb,
                    std::string &error, int ok1, int ok2 = -1)
{
    if (!valid_remote_name_path(rel, error))
        return false;
    return with_connection(
        config, error,
        [&](FtpConn &conn, std::string &io_error)
        {
            int code = 0;
            std::string text;
            if (!send_command(conn, verb + " " + ftp_abs(config, rel), code, text, io_error))
                return false;
            if (code != ok1 && (ok2 < 0 || code != ok2))
            {
                io_error = ftp_prefix() + text;
                return false;
            }
            return true;
        });
}
} // namespace

void ftp_cleanup_thread()
{
    ftp_cache().clear();
}

bool ftp_list(const Config &config, const std::string &rel, std::vector<RemoteEntry> &out,
              std::string &error)
{
    out.clear();
    if (!valid_remote_name_path(rel, error))
        return false;
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        error.clear();
        FtpConn *conn = ftp_get(config, error);
        if (conn == nullptr)
            return false;
        std::string data;
        ListStatus status = fetch_listing(*conn, config, "MLSD", rel, data, error);
        if (status == ListStatus::unsupported)
            status = fetch_listing(*conn, config, "LIST", rel, data, error);
        if (status == ListStatus::ok)
        {
            std::vector<RemoteEntry> parsed;
            if (parse_mlsd(data, parsed))
            {
                out = std::move(parsed);
                return true;
            }
            std::size_t at = 0;
            while (at < data.size())
            {
                std::size_t end = data.find('\n', at);
                if (end == std::string::npos)
                    end = data.size();
                std::string line = data.substr(at, end - at);
                at = end + 1;
                parse_list_line(line, out);
            }
            return true;
        }
        if (!conn->broken)
            return false;
        ftp_drop(conn);
    }
    return false;
}

bool ftp_stat(const Config &config, const std::string &rel, RemoteStat &out, std::string &error)
{
    out = {};
    if (!valid_remote_name_path(rel, error))
        return false;
    const std::string clean = rel.empty() ? "/" : rel;
    if (clean == "/")
    {
        out.dir = true;
        return true;
    }
    return with_connection(
        config, error,
        [&](FtpConn &conn, std::string &io_error)
        {
            int code = 0;
            std::string text;
            if (!send_command(conn, "SIZE " + ftp_abs(config, clean), code, text, io_error))
                return false;
            if (code == 213)
            {
                out.dir = false;
                out.size = std::strtoull(text.c_str(), nullptr, 10);
                int mdtm_code = 0;
                std::string mdtm_text;
                if (send_command(conn, "MDTM " + ftp_abs(config, clean), mdtm_code, mdtm_text,
                                 io_error) &&
                    mdtm_code == 213)
                {
                    std::string stamp = trim_text(mdtm_text);
                    if (stamp.size() >= 14)
                        stamp = stamp.substr(0, 14);
                    (void)parse_timestamp(stamp, out.mtime);
                }
                if (conn.broken)
                    return false;
                return true;
            }
            if (conn.broken)
                return false;
            if (!send_command(conn, "CWD " + ftp_abs(config, clean), code, text, io_error))
                return false;
            if (code == 250)
            {
                out.dir = true;
                const std::string base = ftp_abs(config, "/");
                int restore_code = 0;
                std::string restore_text;
                (void)send_command(conn, "CWD " + base, restore_code, restore_text, io_error);
                return true;
            }
            io_error = ftp_prefix() + clean + lang::t(" introuvable", " not found");
            return false;
        });
}

bool ftp_make_dir(const Config &config, const std::string &rel, std::string &error)
{
    return simple_command(config, rel, "MKD", error, 257, 250);
}

bool ftp_remove_file(const Config &config, const std::string &rel, std::string &error)
{
    return simple_command(config, rel, "DELE", error, 250);
}

bool ftp_remove_dir(const Config &config, const std::string &rel, std::string &error)
{
    return simple_command(config, rel, "RMD", error, 250);
}

bool ftp_rename(const Config &config, const std::string &from_rel, const std::string &to_rel,
                std::string &error)
{
    if (!valid_remote_name_path(from_rel, error) || !valid_remote_name_path(to_rel, error))
        return false;
    return with_connection(
        config, error,
        [&](FtpConn &conn, std::string &io_error)
        {
            int code = 0;
            std::string text;
            if (!send_command(conn, "RNFR " + ftp_abs(config, from_rel), code, text, io_error))
                return false;
            if (code != 350)
            {
                io_error = ftp_prefix() + text;
                return false;
            }
            if (!send_command(conn, "RNTO " + ftp_abs(config, to_rel), code, text, io_error))
                return false;
            if (code != 250)
            {
                io_error = ftp_prefix() + text;
                return false;
            }
            return true;
        });
}

std::unique_ptr<Reader> ftp_open_read(const Config &config, const std::string &rel,
                                      std::string &error)
{
    auto reader = std::make_unique<FtpReader>(config, rel);
    if (!reader->start(error))
        return nullptr;
    return reader;
}

std::unique_ptr<Writer> ftp_open_write(const Config &config, const std::string &rel,
                                       std::string &error)
{
    auto writer = std::make_unique<FtpWriter>(config, rel);
    if (!writer->start(error))
        return nullptr;
    return writer;
}
} // namespace hui::remote::detail
