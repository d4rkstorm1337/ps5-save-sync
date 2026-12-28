// PS5 File Explorer - network share registry and protocol dispatch.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/remote.hpp"
#include "core/lang.hpp"
#include "net/net_util.hpp"
#include "net/remote_internal.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <sys/types.h>

namespace hui::remote
{
namespace
{
std::vector<Config> g_configs;
bool g_loaded = false;

std::string normalize_rel(const std::string &path)
{
    const std::string source = path.empty() ? "/" : path;
    std::vector<std::string> parts;
    std::size_t at = 0;
    while (at < source.size())
    {
        while (at < source.size() && source[at] == '/')
            ++at;
        std::size_t end = at;
        while (end < source.size() && source[end] != '/')
            ++end;
        if (end > at)
        {
            const std::string piece = source.substr(at, end - at);
            if (piece == ".")
            {
            }
            else if (piece == "..")
            {
                if (!parts.empty())
                    parts.pop_back();
            }
            else
            {
                parts.push_back(piece);
            }
        }
        at = end;
    }
    std::string out;
    for (const std::string &part : parts)
    {
        out += '/';
        out += part;
    }
    return out.empty() ? "/" : out;
}

std::string escape_field(const std::string &value)
{
    std::string out;
    for (char c : value)
    {
        if (c == '%')
            out += "%25";
        else if (c == '\t')
            out += "%09";
        else if (c == '\n')
            out += "%0A";
        else if (c == '\r')
            out += "%0D";
        else
            out += c;
    }
    return out;
}

int hex_digit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

std::string unescape_field(const std::string &value)
{
    std::string out;
    for (std::size_t i = 0; i < value.size(); ++i)
    {
        if (value[i] == '%' && i + 2 < value.size())
        {
            const int hi = hex_digit(value[i + 1]);
            const int lo = hex_digit(value[i + 2]);
            if (hi >= 0 && lo >= 0)
            {
                out += static_cast<char>((hi << 4) | lo);
                i += 2;
                continue;
            }
        }
        out += value[i];
    }
    return out;
}

bool save_configs(std::string &error)
{
    const std::string path = config_file_path();
    const std::size_t slash = path.rfind('/');
    if (slash != std::string::npos && slash > 0)
    {
        std::string dir;
        for (std::size_t i = 1; i < slash; ++i)
        {
            if (path[i] != '/')
                continue;
            dir = path.substr(0, i);
            if (!dir.empty())
                (void)mkdir(dir.c_str(), 0755);
        }
#ifndef __PROSPERO__
        (void)mkdir(path.substr(0, slash).c_str(), 0755);
#endif
    }
    std::FILE *file = std::fopen(path.c_str(), "w");
    if (file == nullptr)
    {
        error = lang::t("Impossible d'enregistrer ", "Cannot save ") + path +
                (lang::french() ? " : " : ": ") + std::strerror(errno);
        return false;
    }
    for (const Config &config : g_configs)
    {
        const std::string scheme = config.protocol == Protocol::ftp ? "ftp" : "smb";
        const std::string line = escape_field(config.id) + "\t" + scheme + "\t" +
                                 escape_field(config.name) + "\t" +
                                 escape_field(config.host) + "\t" +
                                 std::to_string(config.port) + "\t" +
                                 escape_field(config.user) + "\t" +
                                 escape_field(config.password) + "\t" +
                                 escape_field(config.domain) + "\t" +
                                 escape_field(config.share) + "\t" +
                                 escape_field(config.path) + "\n";
        std::fwrite(line.data(), 1, line.size(), file);
    }
    if (std::fclose(file) != 0)
    {
        error = lang::t("Écriture impossible : ", "Write failed: ") + std::string(std::strerror(errno));
        return false;
    }
    return true;
}

std::vector<std::string> split_tabs(const std::string &line)
{
    std::vector<std::string> parts;
    std::size_t at = 0;
    for (;;)
    {
        const std::size_t tab = line.find('\t', at);
        if (tab == std::string::npos)
        {
            parts.push_back(line.substr(at));
            break;
        }
        parts.push_back(line.substr(at, tab - at));
        at = tab + 1;
    }
    return parts;
}

bool contains_id(const std::string &id)
{
    for (const Config &config : g_configs)
        if (config.id == id)
            return true;
    return false;
}
} // namespace

std::string config_file_path()
{
#ifdef __PROSPERO__
    return "/download0/hui/network.ini";
#else
    if (const char *custom = std::getenv("PS5_EXPLORER_NETWORK_INI"))
    {
        if (custom[0] != '\0')
            return custom;
    }
    if (const char *home = std::getenv("HOME"))
    {
        if (home[0] != '\0')
            return std::string(home) + "/.config/ps5-file-explorer/network.ini";
    }
    return "/tmp/ps5-file-explorer-network.ini";
#endif
}

void reload()
{
    g_configs.clear();
    g_loaded = true;
    const std::string path = config_file_path();
    std::FILE *file = std::fopen(path.c_str(), "r");
    if (file == nullptr)
        return;
    char raw[4096];
    while (std::fgets(raw, sizeof(raw), file) != nullptr)
    {
        std::string line(raw);
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
            line.pop_back();
        if (line.empty() || line[0] == '#')
            continue;
        const std::vector<std::string> parts = split_tabs(line);
        if (parts.size() < 10)
            continue;
        Config config;
        config.id = unescape_field(parts[0]);
        config.protocol = parts[1] == "smb" ? Protocol::smb : Protocol::ftp;
        config.name = unescape_field(parts[2]);
        config.host = unescape_field(parts[3]);
        config.port = std::atoi(parts[4].c_str());
        config.user = unescape_field(parts[5]);
        config.password = unescape_field(parts[6]);
        config.domain = unescape_field(parts[7]);
        config.share = unescape_field(parts[8]);
        config.path = unescape_field(parts[9]);
        if (config.host.empty())
            continue;
        if (config.port <= 0 || config.port > 65535)
            config.port = default_port(config.protocol);
        if (config.name.empty())
            config.name = default_port(config.protocol) == 21
                              ? "FTP " + config.host
                              : "SMB " + config.host;
        if (config.path.empty())
            config.path = "/";
        g_configs.push_back(std::move(config));
    }
    std::fclose(file);
}

const std::vector<Config> &configs()
{
    if (!g_loaded)
        reload();
    return g_configs;
}

const Config *find(const std::string &id)
{
    if (!g_loaded)
        reload();
    for (const Config &config : g_configs)
        if (config.id == id)
            return &config;
    return nullptr;
}

bool add_config(Config &config, std::string &error)
{
    error.clear();
    if (config.host.empty())
    {
        error = lang::t("Adresse IP du PC manquante", "PC IP address missing");
        return false;
    }
    std::uint32_t address = 0;
    if (!net::parse_ipv4(config.host, address))
    {
        error = lang::t("Adresse IP invalide (ex. 192.168.1.10)", "Invalid IP address (e.g. 192.168.1.10)");
        return false;
    }
    if (config.protocol == Protocol::ftp)
    {
        if (config.port <= 0)
            config.port = 21;
        if (config.port > 65535)
        {
            error = lang::t("Port invalide (1 à 65535)", "Invalid port (1–65535)");
            return false;
        }
        config.path = normalize_rel(config.path);
    }
    else
    {
        while (!config.share.empty() && config.share.front() == '/')
            config.share.erase(config.share.begin());
        while (!config.share.empty() && config.share.back() == '/')
            config.share.pop_back();
        if (config.share.empty())
        {
            error = lang::t("Nom du partage SMB manquant", "SMB share name missing");
            return false;
        }
        config.port = default_port(Protocol::smb);
    }
    if (config.name.empty())
    {
        if (config.protocol == Protocol::ftp)
            config.name = "FTP " + config.host;
        else
            config.name = "SMB " + config.host;
    }
    if (!g_loaded)
        reload();
    if (config.id.empty())
    {
        const std::string prefix = config.protocol == Protocol::ftp ? "ftp" : "smb";
        for (int n = 1; n < 10000; ++n)
        {
            const std::string candidate = prefix + std::to_string(n);
            if (!contains_id(candidate))
            {
                config.id = candidate;
                break;
            }
        }
        if (config.id.empty())
        {
            error = lang::t("Trop de connexions enregistrées", "Too many saved connections");
            return false;
        }
    }
    else
    {
        const Config *existing = find(config.id);
        if (existing != nullptr && existing->protocol != config.protocol)
        {
            error = lang::t("Identifiant déjà utilisé par un autre protocole", "ID already used by another protocol");
            return false;
        }
    }
    bool replaced = false;
    for (Config &entry : g_configs)
    {
        if (entry.id == config.id)
        {
            entry = config;
            replaced = true;
            break;
        }
    }
    if (!replaced)
        g_configs.push_back(config);
    if (!save_configs(error))
        return false;
    return true;
}

bool remove_config(const std::string &id, std::string &error)
{
    error.clear();
    if (!g_loaded)
        reload();
    const auto it = std::remove_if(g_configs.begin(), g_configs.end(),
                                   [&](const Config &config) { return config.id == id; });
    if (it == g_configs.end())
    {
        error = lang::t("Connexion introuvable", "Connection not found");
        return false;
    }
    g_configs.erase(it, g_configs.end());
    return save_configs(error);
}

std::string root_uri(const Config &config)
{
    return (config.protocol == Protocol::ftp ? "ftp://" : "smb://") + config.id;
}

bool is_remote_uri(const std::string &path)
{
    return path.rfind("ftp://", 0) == 0 || path.rfind("smb://", 0) == 0;
}

bool parse_uri(const std::string &path, Config &config, std::string &rel)
{
    if (!is_remote_uri(path))
        return false;
    const bool ftp = path.rfind("ftp://", 0) == 0;
    const std::size_t scheme_length = ftp ? 6 : 6;
    const std::string rest = path.substr(scheme_length);
    const std::size_t slash = rest.find('/');
    const std::string id = slash == std::string::npos ? rest : rest.substr(0, slash);
    if (id.empty())
        return false;
    const Config *found = find(id);
    if (found == nullptr)
        return false;
    if ((found->protocol == Protocol::ftp) != ftp)
        return false;
    config = *found;
    rel = slash == std::string::npos ? "/" : normalize_rel(rest.substr(slash));
    return true;
}

int default_port(Protocol protocol)
{
    return protocol == Protocol::ftp ? 21 : 445;
}

bool list_dir(const Config &config, const std::string &rel, std::vector<RemoteEntry> &out,
              std::string &error)
{
    out.clear();
    if (config.protocol == Protocol::ftp)
        return detail::ftp_list(config, rel, out, error);
    return detail::smb_list(config, rel, out, error);
}

bool stat(const Config &config, const std::string &rel, RemoteStat &out, std::string &error)
{
    if (config.protocol == Protocol::ftp)
        return detail::ftp_stat(config, rel, out, error);
    return detail::smb_stat(config, rel, out, error);
}

bool make_dir(const Config &config, const std::string &rel, std::string &error)
{
    if (config.protocol == Protocol::ftp)
        return detail::ftp_make_dir(config, rel, error);
    return detail::smb_make_dir(config, rel, error);
}

bool remove_file(const Config &config, const std::string &rel, std::string &error)
{
    if (config.protocol == Protocol::ftp)
        return detail::ftp_remove_file(config, rel, error);
    return detail::smb_remove_file(config, rel, error);
}

bool remove_dir(const Config &config, const std::string &rel, std::string &error)
{
    if (config.protocol == Protocol::ftp)
        return detail::ftp_remove_dir(config, rel, error);
    return detail::smb_remove_dir(config, rel, error);
}

bool rename_path(const Config &config, const std::string &from_rel, const std::string &to_rel,
                 std::string &error)
{
    if (config.protocol == Protocol::ftp)
        return detail::ftp_rename(config, from_rel, to_rel, error);
    return detail::smb_rename(config, from_rel, to_rel, error);
}

std::unique_ptr<Reader> open_read(const Config &config, const std::string &rel,
                                  std::string &error)
{
    if (config.protocol == Protocol::ftp)
        return detail::ftp_open_read(config, rel, error);
    return detail::smb_open_read(config, rel, error);
}

std::unique_ptr<Writer> open_write(const Config &config, const std::string &rel,
                                   std::string &error)
{
    if (config.protocol == Protocol::ftp)
        return detail::ftp_open_write(config, rel, error);
    return detail::smb_open_write(config, rel, error);
}

void cleanup_thread()
{
    detail::ftp_cleanup_thread();
    detail::smb_cleanup_thread();
}
} // namespace hui::remote
