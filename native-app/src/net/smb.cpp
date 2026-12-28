// PS5 File Explorer - Samba (SMB2/3) client backed by libsmb2.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/net_util.hpp"
#include "core/lang.hpp"
#include "net/remote_internal.hpp"
#include <memory>
#include <string>
#include <vector>

#ifdef __PROSPERO__
extern "C"
{
#include <smb2/smb2.h>
#include <smb2/libsmb2.h>
}
#include <fcntl.h>
#include <pthread.h>
#include <unordered_map>

namespace hui::remote::detail
{
namespace
{
const char *smb_prefix()
{
    return lang::t("SMB : ", "SMB: ");
}

struct SmbSession
{
    smb2_context *ctx = nullptr;
    bool broken = false;
    std::string key;
    ~SmbSession()
    {
        if (ctx != nullptr)
            smb2_destroy_context(ctx);
    }
};

using SmbCacheMap = std::unordered_map<std::string, std::unique_ptr<SmbSession>>;
pthread_key_t g_smb_cache_key;
pthread_once_t g_smb_cache_once = PTHREAD_ONCE_INIT;

void destroy_smb_cache(void *pointer)
{
    delete static_cast<SmbCacheMap *>(pointer);
}

void create_smb_cache_key()
{
    (void)pthread_key_create(&g_smb_cache_key, destroy_smb_cache);
}

SmbCacheMap &smb_cache()
{
    (void)pthread_once(&g_smb_cache_once, create_smb_cache_key);
    auto *cache = static_cast<SmbCacheMap *>(pthread_getspecific(g_smb_cache_key));
    if (cache == nullptr)
    {
        cache = new SmbCacheMap();
        (void)pthread_setspecific(g_smb_cache_key, cache);
    }
    return *cache;
}

std::string session_key(const Config &config)
{
    return config.id + "|" + config.host + "|" + config.share + "|" + config.user + "|" +
           config.password + "|" + config.domain;
}

std::string smb_path(const std::string &rel)
{
    if (rel.empty() || rel == "/")
        return {};
    return rel.front() == '/' ? rel.substr(1) : rel;
}

std::string smb_error(smb2_context *ctx, int rc)
{
    const char *text = smb2_get_error(ctx);
    if (text != nullptr && text[0] != '\0')
        return text;
    return std::to_string(rc);
}

SmbSession *smb_get(const Config &config, std::string &error)
{
    auto &cache = smb_cache();
    const std::string key = session_key(config);
    auto known = cache.find(key);
    if (known != cache.end())
    {
        if (!known->second->broken && known->second->ctx != nullptr)
            return known->second.get();
        cache.erase(known);
    }
    net::ensure_network();
    auto session = std::make_unique<SmbSession>();
    session->key = key;
    session->ctx = smb2_init_context();
    if (session->ctx == nullptr)
    {
        error = lang::t("SMB : impossible d'initialiser le client", "SMB: cannot initialize client");
        return nullptr;
    }
    smb2_set_security_mode(session->ctx, SMB2_NEGOTIATE_SIGNING_ENABLED);
    smb2_set_version(session->ctx, SMB2_VERSION_ANY);
    smb2_set_timeout(session->ctx, 25);
    std::string user = config.user;
    std::string domain = config.domain;
    if (domain.empty())
    {
        const std::size_t slash = user.find('\\');
        if (slash != std::string::npos)
        {
            domain = user.substr(0, slash);
            user = user.substr(slash + 1);
        }
    }
    if (!domain.empty())
        smb2_set_domain(session->ctx, domain.c_str());
    if (!config.password.empty())
        smb2_set_password(session->ctx, config.password.c_str());
    const int rc = smb2_connect_share(session->ctx, config.host.c_str(), config.share.c_str(),
                                      user.empty() ? nullptr : user.c_str());
    if (rc != 0)
    {
        error = "SMB " + config.host + "/" + config.share + " : " +
                smb_error(session->ctx, rc);
        return nullptr;
    }
    SmbSession *result = session.get();
    cache.emplace(key, std::move(session));
    return result;
}

class SmbReader final : public Reader
{
  public:
    SmbReader(SmbSession *session, smb2fh *handle)
        : session_(session), handle_(handle), max_read_(smb2_get_max_read_size(session->ctx))
    {
        if (max_read_ == 0)
            max_read_ = 65536;
    }
    ~SmbReader() override
    {
        if (handle_ != nullptr && session_ != nullptr && !session_->broken)
            (void)smb2_close(session_->ctx, handle_);
        handle_ = nullptr;
    }
    long read(void *buffer, std::size_t size) override
    {
        if (handle_ == nullptr)
            return error_.empty() ? 0 : -1;
        std::size_t request = size;
        if (request > max_read_)
            request = max_read_;
        if (request == 0)
            return 0;
        const int rc = smb2_pread(session_->ctx, handle_, static_cast<uint8_t *>(buffer),
                                  static_cast<uint32_t>(request), offset_);
        if (rc < 0)
        {
            error_ = smb_prefix() + smb_error(session_->ctx, rc);
            session_->broken = true;
            handle_ = nullptr;
            return -1;
        }
        offset_ += static_cast<std::uint64_t>(rc);
        return rc;
    }
    const std::string &error() const override
    {
        return error_;
    }

  private:
    SmbSession *session_ = nullptr;
    smb2fh *handle_ = nullptr;
    std::uint32_t max_read_ = 65536;
    std::uint64_t offset_ = 0;
    std::string error_;
};

class SmbWriter final : public Writer
{
  public:
    SmbWriter(SmbSession *session, smb2fh *handle)
        : session_(session), handle_(handle), max_write_(smb2_get_max_write_size(session->ctx))
    {
        if (max_write_ == 0)
            max_write_ = 65536;
    }
    ~SmbWriter() override
    {
        if (handle_ != nullptr && session_ != nullptr && !session_->broken)
            (void)smb2_close(session_->ctx, handle_);
        handle_ = nullptr;
    }
    bool write(const void *data, std::size_t size) override
    {
        if (handle_ == nullptr)
            return false;
        const uint8_t *cursor = static_cast<const uint8_t *>(data);
        std::size_t remaining = size;
        while (remaining > 0)
        {
            std::uint32_t chunk = static_cast<std::uint32_t>(
                remaining > max_write_ ? max_write_ : remaining);
            const int rc = smb2_pwrite(session_->ctx, handle_, cursor, chunk, offset_);
            if (rc < 0)
            {
                error_ = smb_prefix() + smb_error(session_->ctx, rc);
                session_->broken = true;
                handle_ = nullptr;
                return false;
            }
            if (rc == 0)
            {
                error_ = lang::t("SMB : écriture incomplète", "SMB: incomplete write");
                session_->broken = true;
                handle_ = nullptr;
                return false;
            }
            cursor += rc;
            remaining -= static_cast<std::size_t>(rc);
            offset_ += static_cast<std::uint64_t>(rc);
        }
        return true;
    }
    bool finish() override
    {
        if (handle_ == nullptr)
            return error_.empty();
        const int rc = smb2_close(session_->ctx, handle_);
        handle_ = nullptr;
        if (rc != 0)
        {
            error_ = smb_prefix() + smb_error(session_->ctx, rc);
            return false;
        }
        return true;
    }
    const std::string &error() const override
    {
        return error_;
    }

  private:
    SmbSession *session_ = nullptr;
    smb2fh *handle_ = nullptr;
    std::uint32_t max_write_ = 65536;
    std::uint64_t offset_ = 0;
    std::string error_;
};
} // namespace

void smb_cleanup_thread()
{
    smb_cache().clear();
}

bool smb_list(const Config &config, const std::string &rel, std::vector<RemoteEntry> &out,
              std::string &error)
{
    out.clear();
    SmbSession *session = smb_get(config, error);
    if (session == nullptr)
        return false;
    const std::string path = smb_path(rel);
    smb2dir *dir = smb2_opendir(session->ctx, path.c_str());
    if (dir == nullptr)
    {
        error = smb_prefix() + smb_error(session->ctx, -1);
        return false;
    }
    for (;;)
    {
        smb2dirent *entry = smb2_readdir(session->ctx, dir);
        if (entry == nullptr)
            break;
        if (entry->name == nullptr)
            continue;
        const std::string name = entry->name;
        if (name == "." || name == "..")
            continue;
        RemoteEntry row;
        row.name = name;
        row.dir = entry->st.smb2_type == SMB2_TYPE_DIRECTORY;
        row.size = static_cast<std::uint64_t>(entry->st.smb2_size);
        row.mtime = static_cast<std::int64_t>(entry->st.smb2_mtime);
        out.push_back(std::move(row));
    }
    smb2_closedir(session->ctx, dir);
    return true;
}

bool smb_stat(const Config &config, const std::string &rel, RemoteStat &out, std::string &error)
{
    out = {};
    if (rel.empty() || rel == "/")
    {
        out.dir = true;
        return true;
    }
    SmbSession *session = smb_get(config, error);
    if (session == nullptr)
        return false;
    const std::string path = smb_path(rel);
    struct smb2_stat_64 st
    {
    };
    const int rc = smb2_stat(session->ctx, path.c_str(), &st);
    if (rc != 0)
    {
        error = smb_prefix() + smb_error(session->ctx, rc);
        return false;
    }
    out.dir = st.smb2_type == SMB2_TYPE_DIRECTORY;
    out.size = static_cast<std::uint64_t>(st.smb2_size);
    out.mtime = static_cast<std::int64_t>(st.smb2_mtime);
    return true;
}

bool smb_make_dir(const Config &config, const std::string &rel, std::string &error)
{
    const std::string path = smb_path(rel);
    if (path.empty())
    {
        error = lang::t("SMB : nom de dossier invalide", "SMB: invalid folder name");
        return false;
    }
    SmbSession *session = smb_get(config, error);
    if (session == nullptr)
        return false;
    const int rc = smb2_mkdir(session->ctx, path.c_str());
    if (rc != 0)
    {
        error = smb_prefix() + smb_error(session->ctx, rc);
        return false;
    }
    return true;
}

bool smb_remove_file(const Config &config, const std::string &rel, std::string &error)
{
    const std::string path = smb_path(rel);
    if (path.empty())
    {
        error = lang::t("SMB : fichier invalide", "SMB: invalid file");
        return false;
    }
    SmbSession *session = smb_get(config, error);
    if (session == nullptr)
        return false;
    const int rc = smb2_unlink(session->ctx, path.c_str());
    if (rc != 0)
    {
        error = smb_prefix() + smb_error(session->ctx, rc);
        return false;
    }
    return true;
}

bool smb_remove_dir(const Config &config, const std::string &rel, std::string &error)
{
    const std::string path = smb_path(rel);
    if (path.empty())
    {
        error = lang::t("SMB : dossier invalide", "SMB: invalid folder");
        return false;
    }
    SmbSession *session = smb_get(config, error);
    if (session == nullptr)
        return false;
    const int rc = smb2_rmdir(session->ctx, path.c_str());
    if (rc != 0)
    {
        error = smb_prefix() + smb_error(session->ctx, rc);
        return false;
    }
    return true;
}

bool smb_rename(const Config &config, const std::string &from_rel, const std::string &to_rel,
                std::string &error)
{
    const std::string from = smb_path(from_rel);
    const std::string to = smb_path(to_rel);
    if (from.empty() || to.empty())
    {
        error = lang::t("SMB : renommage invalide", "SMB: invalid rename");
        return false;
    }
    SmbSession *session = smb_get(config, error);
    if (session == nullptr)
        return false;
    const int rc = smb2_rename(session->ctx, from.c_str(), to.c_str());
    if (rc != 0)
    {
        error = smb_prefix() + smb_error(session->ctx, rc);
        return false;
    }
    return true;
}

std::unique_ptr<Reader> smb_open_read(const Config &config, const std::string &rel,
                                      std::string &error)
{
    const std::string path = smb_path(rel);
    if (path.empty())
    {
        error = lang::t("SMB : fichier invalide", "SMB: invalid file");
        return nullptr;
    }
    SmbSession *session = smb_get(config, error);
    if (session == nullptr)
        return nullptr;
    smb2fh *handle = smb2_open(session->ctx, path.c_str(), O_RDONLY);
    if (handle == nullptr)
    {
        error = smb_prefix() + smb_error(session->ctx, -1);
        return nullptr;
    }
    return std::make_unique<SmbReader>(session, handle);
}

std::unique_ptr<Writer> smb_open_write(const Config &config, const std::string &rel,
                                       std::string &error)
{
    const std::string path = smb_path(rel);
    if (path.empty())
    {
        error = lang::t("SMB : fichier invalide", "SMB: invalid file");
        return nullptr;
    }
    SmbSession *session = smb_get(config, error);
    if (session == nullptr)
        return nullptr;
    smb2fh *handle = smb2_open(session->ctx, path.c_str(), O_WRONLY | O_CREAT | O_TRUNC);
    if (handle == nullptr)
    {
        error = smb_prefix() + smb_error(session->ctx, -1);
        return nullptr;
    }
    return std::make_unique<SmbWriter>(session, handle);
}
} // namespace hui::remote::detail
#else
namespace hui::remote::detail
{
namespace
{
bool unavailable(std::string &error)
{
    error = lang::t("SMB : disponible uniquement sur PS5", "SMB: available on PS5 only");
    return false;
}
} // namespace

void smb_cleanup_thread()
{
}

bool smb_list(const Config &, const std::string &, std::vector<RemoteEntry> &, std::string &error)
{
    return unavailable(error);
}
bool smb_stat(const Config &, const std::string &, RemoteStat &, std::string &error)
{
    return unavailable(error);
}
bool smb_make_dir(const Config &, const std::string &, std::string &error)
{
    return unavailable(error);
}
bool smb_remove_file(const Config &, const std::string &, std::string &error)
{
    return unavailable(error);
}
bool smb_remove_dir(const Config &, const std::string &, std::string &error)
{
    return unavailable(error);
}
bool smb_rename(const Config &, const std::string &, const std::string &, std::string &error)
{
    return unavailable(error);
}
std::unique_ptr<Reader> smb_open_read(const Config &, const std::string &, std::string &error)
{
    (void)unavailable(error);
    return nullptr;
}
std::unique_ptr<Writer> smb_open_write(const Config &, const std::string &, std::string &error)
{
    (void)unavailable(error);
    return nullptr;
}
} // namespace hui::remote::detail
#endif
