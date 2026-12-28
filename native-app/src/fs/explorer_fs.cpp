// PS5 File Explorer - real POSIX filesystem layer and background operations.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "fs/explorer_fs.hpp"
#include "core/lang.hpp"
#include "net/remote.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <functional>
#include <memory>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <utime.h>
#include <unistd.h>

namespace hui::fsx
{
namespace
{
bool ends_with_ci(const std::string &name, const char *suffix)
{
    const std::size_t n = std::strlen(suffix);
    if (name.size() < n + 2 || name[name.size() - n - 1] != '.')
        return false;
    const std::size_t at = name.size() - n;
    for (std::size_t i = 0; i < n; ++i)
    {
        char a = name[at + i];
        char b = suffix[i];
        if (a >= 'A' && a <= 'Z')
            a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z')
            b = static_cast<char>(b - 'A' + 'a');
        if (a != b)
            return false;
    }
    return true;
}

std::string errno_text()
{
    return std::strerror(errno);
}

bool valid_name(const std::string &name)
{
    if (name.empty() || name == "." || name == "..")
        return false;
    if (name.find('/') != std::string::npos)
        return false;
    if (name.size() > 255)
        return false;
    return true;
}

std::string normalize_plain(const std::string &path)
{
    if (path.empty())
        return "/";
    std::vector<std::string> parts;
    std::size_t at = 0;
    while (at < path.size())
    {
        while (at < path.size() && path[at] == '/')
            ++at;
        std::size_t end = at;
        while (end < path.size() && path[end] != '/')
            ++end;
        if (end > at)
        {
            const std::string piece = path.substr(at, end - at);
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
    for (const std::string &piece : parts)
    {
        out += '/';
        out += piece;
    }
    return out.empty() ? "/" : out;
}

bool split_remote(const std::string &path, std::string &prefix, std::string &rel)
{
    if (!remote::is_remote_uri(path))
        return false;
    const std::size_t scheme = path.find("://");
    if (scheme == std::string::npos)
        return false;
    const std::size_t start = scheme + 3;
    const std::size_t slash = path.find('/', start);
    if (slash == start)
        return false;
    if (slash == std::string::npos)
    {
        prefix = path;
        rel = "/";
        return prefix.size() > start;
    }
    prefix = path.substr(0, slash);
    rel = normalize_plain(path.substr(slash));
    return true;
}

void add_place(std::vector<Place> &out, const std::string &path, const char *name, bool removable,
               bool drive)
{
    if (access(path.c_str(), R_OK | X_OK) != 0)
        return;
    for (const Place &known : out)
    {
        if (known.path == path)
            return;
    }
    out.push_back({path, name, removable, drive});
}

// ---- worker helpers -------------------------------------------------------

struct Worker
{
    std::mutex *mutex = nullptr;
    JobProgress *progress = nullptr;
    std::atomic<bool> *cancel = nullptr;

    bool stopped() const
    {
        return cancel->load();
    }

    void update(const std::function<void(JobProgress &)> &edit)
    {
        std::lock_guard<std::mutex> lock(*mutex);
        edit(*progress);
    }

    void current(const std::string &path)
    {
        update([&](JobProgress &p) { p.current = path; });
    }

    void fail(const std::string &message)
    {
        update([&](JobProgress &p)
               {
                   if (p.error.empty())
                       p.error = message;
               });
    }
};

void stat_tree(const std::string &path, TreeStats &stats, int depth)
{
    if (depth > 64)
        return;
    if (remote::is_remote_uri(path))
    {
        remote::Config config;
        std::string rel;
        std::string error;
        if (!remote::parse_uri(path, config, rel))
            return;
        remote::RemoteStat info;
        if (!remote::stat(config, rel, info, error))
            return;
        if (info.dir)
        {
            stats.folders += 1;
            std::vector<remote::RemoteEntry> list;
            if (remote::list_dir(config, rel, list, error))
            {
                for (const remote::RemoteEntry &entry : list)
                    stat_tree(join_path(path, entry.name), stats, depth + 1);
            }
        }
        else
        {
            stats.files += 1;
            stats.bytes += info.size;
        }
        return;
    }
    struct stat st
    {
    };
    if (lstat(path.c_str(), &st) != 0)
        return;
    if (S_ISDIR(st.st_mode))
    {
        stats.folders += 1;
        DIR *dir = opendir(path.c_str());
        if (dir == nullptr)
            return;
        for (;;)
        {
            struct dirent *entry = readdir(dir);
            if (entry == nullptr)
                break;
            if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0)
                continue;
            stat_tree(join_path(path, entry->d_name), stats, depth + 1);
        }
        closedir(dir);
    }
    else if (S_ISLNK(st.st_mode))
    {
        stats.files += 1;
    }
    else
    {
        stats.files += 1;
        stats.bytes += static_cast<std::uint64_t>(st.st_size > 0 ? st.st_size : 0);
    }
}

bool remove_raw(const std::string &path, int depth)
{
    if (depth > 64)
        return false;
    struct stat st
    {
    };
    if (lstat(path.c_str(), &st) != 0)
        return errno == ENOENT;
    if (!S_ISDIR(st.st_mode))
        return unlink(path.c_str()) == 0 || errno == ENOENT;
    DIR *dir = opendir(path.c_str());
    if (dir == nullptr)
        return false;
    bool ok = true;
    for (;;)
    {
        struct dirent *entry = readdir(dir);
        if (entry == nullptr)
            break;
        if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0)
            continue;
        if (!remove_raw(join_path(path, entry->d_name), depth + 1))
            ok = false;
    }
    closedir(dir);
    if (!ok)
        return false;
    return rmdir(path.c_str()) == 0 || errno == ENOENT;
}

bool remove_network(Worker &worker, const std::string &path, int depth);
bool copy_network(Worker &worker, const std::string &src, const std::string &dst, int depth);

bool remove_tracked(Worker &worker, const std::string &path, int depth)
{
    if (depth > 64)
        return false;
    if (remote::is_remote_uri(path))
        return remove_network(worker, path, depth);
    if (worker.stopped())
        return false;
    struct stat st
    {
    };
    if (lstat(path.c_str(), &st) != 0)
        return errno == ENOENT;
    if (S_ISDIR(st.st_mode))
    {
        DIR *dir = opendir(path.c_str());
        if (dir == nullptr)
        {
            worker.fail(path + " : " + errno_text());
            return false;
        }
        bool ok = true;
        for (;;)
        {
            struct dirent *entry = readdir(dir);
            if (entry == nullptr)
                break;
            if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0)
                continue;
            if (!remove_tracked(worker, join_path(path, entry->d_name), depth + 1))
                ok = false;
        }
        closedir(dir);
        if (!ok)
            return false;
        worker.current(path);
        if (rmdir(path.c_str()) != 0)
        {
            worker.fail(path + " : " + errno_text());
            return false;
        }
        worker.update([&](JobProgress &p) { p.items_done += 1; });
        return true;
    }
    std::uint64_t bytes = static_cast<std::uint64_t>(st.st_size > 0 ? st.st_size : 0);
    worker.current(path);
    if (unlink(path.c_str()) != 0)
    {
        worker.fail(path + " : " + errno_text());
        return false;
    }
    worker.update(
        [&](JobProgress &p)
        {
            p.bytes_done += bytes;
            p.items_done += 1;
        });
    return true;
}

bool copy_file(Worker &worker, const std::string &src, const std::string &dst,
               const struct stat &st)
{
    const int in = open(src.c_str(), O_RDONLY);
    if (in < 0)
    {
        worker.fail(src + " : " + errno_text());
        return false;
    }
    const int mode = static_cast<int>(st.st_mode & 0777);
    const int out = open(dst.c_str(), O_WRONLY | O_CREAT | O_EXCL, mode != 0 ? mode : 0644);
    if (out < 0)
    {
        const std::string reason = errno_text();
        close(in);
        worker.fail(dst + " : " + reason);
        return false;
    }
    char buffer[16 * 1024];
    bool ok = true;
    for (;;)
    {
        if (worker.stopped())
        {
            ok = false;
            break;
        }
        const ssize_t got = read(in, buffer, sizeof(buffer));
        if (got < 0)
        {
            if (errno == EINTR)
                continue;
            worker.fail(src + " : " + errno_text());
            ok = false;
            break;
        }
        if (got == 0)
            break;
        ssize_t written = 0;
        while (written < got)
        {
            const ssize_t put = write(out, buffer + written, static_cast<std::size_t>(got - written));
            if (put < 0)
            {
                if (errno == EINTR)
                    continue;
                worker.fail(dst + " : " + errno_text());
                ok = false;
                break;
            }
            written += put;
        }
        if (!ok)
            break;
        worker.update([&](JobProgress &p)
                      { p.bytes_done += static_cast<std::uint64_t>(written); });
    }
    if (close(out) != 0 && ok)
    {
        worker.fail(dst + " : " + errno_text());
        ok = false;
    }
    close(in);
    if (ok)
    {
        struct utimbuf times;
        times.actime = st.st_atime;
        times.modtime = st.st_mtime;
        (void)utime(dst.c_str(), &times);
    }
    return ok;
}

bool copy_tracked(Worker &worker, const std::string &src, const std::string &dst, int depth)
{
    if (depth > 64)
    {
        worker.fail(lang::t("Arborescence trop profonde : ", "Tree too deep: ") + src);
        return false;
    }
    if (remote::is_remote_uri(src) || remote::is_remote_uri(dst))
        return copy_network(worker, src, dst, depth);
    if (worker.stopped())
        return false;
    struct stat st
    {
    };
    if (lstat(src.c_str(), &st) != 0)
    {
        worker.fail(src + " : " + errno_text());
        return false;
    }
    worker.current(src);
    if (S_ISLNK(st.st_mode))
    {
        char target[4096];
        const ssize_t count = readlink(src.c_str(), target, sizeof(target) - 1);
        if (count < 0)
        {
            worker.fail(src + " : " + errno_text());
            return false;
        }
        target[count] = '\0';
        if (symlink(target, dst.c_str()) != 0)
        {
            worker.fail(dst + " : " + errno_text());
            return false;
        }
        worker.update([&](JobProgress &p) { p.items_done += 1; });
        return true;
    }
    if (S_ISDIR(st.st_mode))
    {
        const int mode = static_cast<int>(st.st_mode & 0777);
        if (mkdir(dst.c_str(), mode != 0 ? (mode | 0700) : 0755) != 0)
        {
            worker.fail(dst + " : " + errno_text());
            return false;
        }
        DIR *dir = opendir(src.c_str());
        if (dir == nullptr)
        {
            worker.fail(src + " : " + errno_text());
            return false;
        }
        bool ok = true;
        for (;;)
        {
            struct dirent *entry = readdir(dir);
            if (entry == nullptr)
                break;
            if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0)
                continue;
            if (!copy_tracked(worker, join_path(src, entry->d_name), join_path(dst, entry->d_name),
                              depth + 1))
            {
                ok = false;
                break;
            }
        }
        closedir(dir);
        if (!ok)
            return false;
        if (chmod(dst.c_str(), mode != 0 ? mode : 0755) != 0)
        {
            // A read-only mode can be refused on some targets; the copy is still valid.
        }
        struct utimbuf times;
        times.actime = st.st_atime;
        times.modtime = st.st_mtime;
        (void)utime(dst.c_str(), &times);
        worker.update([&](JobProgress &p) { p.items_done += 1; });
        return true;
    }
    if (!S_ISREG(st.st_mode))
    {
        // Device nodes, fifos and sockets are not copied.
        worker.update([&](JobProgress &p) { p.items_done += 1; });
        return true;
    }
    if (!copy_file(worker, src, dst, st))
        return false;
    worker.update([&](JobProgress &p) { p.items_done += 1; });
    return true;
}

bool remove_any_raw(const std::string &path, int depth)
{
    if (depth > 64)
        return false;
    if (!remote::is_remote_uri(path))
        return remove_raw(path, depth);
    remote::Config config;
    std::string rel;
    if (!remote::parse_uri(path, config, rel))
        return false;
    remote::RemoteStat info;
    std::string error;
    if (!remote::stat(config, rel, info, error))
        return false;
    if (!info.dir)
        return remote::remove_file(config, rel, error);
    std::vector<remote::RemoteEntry> list;
    if (!remote::list_dir(config, rel, list, error))
        return false;
    bool ok = true;
    for (const remote::RemoteEntry &entry : list)
    {
        if (!remove_any_raw(join_path(path, entry.name), depth + 1))
            ok = false;
    }
    if (!ok)
        return false;
    return remote::remove_dir(config, rel, error);
}

bool remove_network(Worker &worker, const std::string &path, int depth)
{
    if (depth > 64)
        return false;
    if (worker.stopped())
        return false;
    remote::Config config;
    std::string rel;
    if (!remote::parse_uri(path, config, rel))
    {
        worker.fail(lang::t("Connexion réseau introuvable : ", "Network connection not found: ") + path);
        return false;
    }
    remote::RemoteStat info;
    std::string error;
    if (!remote::stat(config, rel, info, error))
    {
        worker.fail(path + " : " + error);
        return false;
    }
    if (info.dir)
    {
        std::vector<remote::RemoteEntry> list;
        if (!remote::list_dir(config, rel, list, error))
        {
            worker.fail(path + " : " + error);
            return false;
        }
        for (const remote::RemoteEntry &entry : list)
        {
            if (!remove_network(worker, join_path(path, entry.name), depth + 1))
                return false;
        }
        worker.current(path);
        if (!remote::remove_dir(config, rel, error))
        {
            worker.fail(path + " : " + error);
            return false;
        }
        worker.update([&](JobProgress &p) { p.items_done += 1; });
        return true;
    }
    const std::uint64_t bytes = info.size;
    worker.current(path);
    if (!remote::remove_file(config, rel, error))
    {
        worker.fail(path + " : " + error);
        return false;
    }
    worker.update([&](JobProgress &p)
                  {
                      p.bytes_done += bytes;
                      p.items_done += 1;
                  });
    return true;
}

bool copy_network(Worker &worker, const std::string &src, const std::string &dst, int depth)
{
    if (depth > 64)
    {
        worker.fail(lang::t("Arborescence trop profonde : ", "Tree too deep: ") + src);
        return false;
    }
    if (worker.stopped())
        return false;
    const bool src_remote = remote::is_remote_uri(src);
    const bool dst_remote = remote::is_remote_uri(dst);
    std::string error;
    bool src_dir = false;
    std::int64_t src_mtime = 0;
    if (src_remote)
    {
        remote::Config config;
        std::string rel;
        if (!remote::parse_uri(src, config, rel))
        {
            worker.fail(lang::t("Connexion réseau introuvable : ", "Network connection not found: ") + src);
            return false;
        }
        remote::RemoteStat info;
        if (!remote::stat(config, rel, info, error))
        {
            worker.fail(src + " : " + error);
            return false;
        }
        src_dir = info.dir;
        src_mtime = info.mtime;
    }
    else
    {
        struct stat st
        {
        };
        if (lstat(src.c_str(), &st) != 0)
        {
            worker.fail(src + " : " + errno_text());
            return false;
        }
        if (S_ISLNK(st.st_mode))
        {
            struct stat target
            {
            };
            if (stat(src.c_str(), &target) != 0 || !S_ISREG(target.st_mode))
            {
                worker.fail(src + lang::t(" : lien symbolique non pris en charge vers le réseau", " : symlink not supported over the network"));
                return false;
            }
        }
        else if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode))
        {
            worker.update([&](JobProgress &p) { p.items_done += 1; });
            return true;
        }
        src_dir = S_ISDIR(st.st_mode);
        src_mtime = static_cast<std::int64_t>(st.st_mtime);
    }
    worker.current(src);

    if (src_dir)
    {
        if (dst_remote)
        {
            remote::Config config;
            std::string rel;
            if (!remote::parse_uri(dst, config, rel))
            {
                worker.fail(lang::t("Connexion réseau introuvable : ", "Network connection not found: ") + dst);
                return false;
            }
            if (!remote::make_dir(config, rel, error))
            {
                worker.fail(dst + " : " + error);
                return false;
            }
        }
        else if (mkdir(dst.c_str(), 0755) != 0)
        {
            worker.fail(dst + " : " + errno_text());
            return false;
        }
        bool ok = true;
        if (src_remote)
        {
            remote::Config config;
            std::string rel;
            if (!remote::parse_uri(src, config, rel))
                return false;
            std::vector<remote::RemoteEntry> list;
            if (!remote::list_dir(config, rel, list, error))
            {
                worker.fail(src + " : " + error);
                return false;
            }
            for (const remote::RemoteEntry &entry : list)
            {
                if (worker.stopped())
                    return false;
                if (!copy_network(worker, join_path(src, entry.name),
                                  join_path(dst, entry.name), depth + 1))
                {
                    ok = false;
                    break;
                }
            }
        }
        else
        {
            DIR *dir = opendir(src.c_str());
            if (dir == nullptr)
            {
                worker.fail(src + " : " + errno_text());
                return false;
            }
            for (;;)
            {
                struct dirent *entry = readdir(dir);
                if (entry == nullptr)
                    break;
                if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0)
                    continue;
                if (!copy_network(worker, join_path(src, entry->d_name),
                                  join_path(dst, entry->d_name), depth + 1))
                {
                    ok = false;
                    break;
                }
            }
            closedir(dir);
        }
        if (!ok)
            return false;
        worker.update([&](JobProgress &p) { p.items_done += 1; });
        return true;
    }

    if (src_remote && dst_remote)
    {
        worker.fail(lang::t("Copie entre deux serveurs réseau non prise en charge", "Copy between two network servers is not supported"));
        return false;
    }

    if (src_remote)
    {
        remote::Config config;
        std::string rel;
        if (!remote::parse_uri(src, config, rel))
        {
            worker.fail(lang::t("Connexion réseau introuvable : ", "Network connection not found: ") + src);
            return false;
        }
        std::unique_ptr<remote::Reader> reader = remote::open_read(config, rel, error);
        if (!reader)
        {
            worker.fail(src + " : " + error);
            return false;
        }
        const int out = open(dst.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (out < 0)
        {
            worker.fail(dst + " : " + errno_text());
            return false;
        }
        char buffer[16 * 1024];
        bool ok = true;
        for (;;)
        {
            if (worker.stopped())
            {
                ok = false;
                break;
            }
            const long got = reader->read(buffer, sizeof(buffer));
            if (got < 0)
            {
                worker.fail(src + " : " + reader->error());
                ok = false;
                break;
            }
            if (got == 0)
                break;
            ssize_t written = 0;
            while (written < got)
            {
                const ssize_t put =
                    write(out, buffer + written, static_cast<std::size_t>(got - written));
                if (put < 0)
                {
                    if (errno == EINTR)
                        continue;
                    worker.fail(dst + " : " + errno_text());
                    ok = false;
                    break;
                }
                written += put;
            }
            if (!ok)
                break;
            worker.update([&](JobProgress &p)
                          { p.bytes_done += static_cast<std::uint64_t>(got); });
        }
        if (close(out) != 0 && ok)
        {
            worker.fail(dst + " : " + errno_text());
            ok = false;
        }
        if (ok && src_mtime > 0)
        {
            struct utimbuf times;
            times.actime = static_cast<time_t>(src_mtime);
            times.modtime = static_cast<time_t>(src_mtime);
            (void)utime(dst.c_str(), &times);
        }
        if (ok)
            worker.update([&](JobProgress &p) { p.items_done += 1; });
        return ok;
    }

    remote::Config config;
    std::string rel;
    if (!remote::parse_uri(dst, config, rel))
    {
        worker.fail(lang::t("Connexion réseau introuvable : ", "Network connection not found: ") + dst);
        return false;
    }
    const int in = open(src.c_str(), O_RDONLY);
    if (in < 0)
    {
        worker.fail(src + " : " + errno_text());
        return false;
    }
    std::unique_ptr<remote::Writer> writer = remote::open_write(config, rel, error);
    if (!writer)
    {
        close(in);
        worker.fail(dst + " : " + error);
        return false;
    }
    char buffer[16 * 1024];
    bool ok = true;
    for (;;)
    {
        if (worker.stopped())
        {
            ok = false;
            break;
        }
        const ssize_t got = read(in, buffer, sizeof(buffer));
        if (got < 0)
        {
            if (errno == EINTR)
                continue;
            worker.fail(src + " : " + errno_text());
            ok = false;
            break;
        }
        if (got == 0)
            break;
        if (!writer->write(buffer, static_cast<std::size_t>(got)))
        {
            worker.fail(dst + " : " + writer->error());
            ok = false;
            break;
        }
        worker.update([&](JobProgress &p)
                      { p.bytes_done += static_cast<std::uint64_t>(got); });
    }
    close(in);
    if (ok && !writer->finish())
    {
        worker.fail(dst + " : " + writer->error());
        ok = false;
    }
    if (ok)
        worker.update([&](JobProgress &p) { p.items_done += 1; });
    return ok;
}

} // namespace

Kind classify(const std::string &name, bool dir)
{
    if (dir)
        return Kind::folder;
    static const char *kImages[] = {"png", "jpg", "jpeg", "webp", "gif", "bmp",
                                    "tif", "tiff", "heic", "heif", "avif"};
    static const char *kMusic[] = {"mp3", "ogg", "oga", "flac", "wav", "opus", "m4a", "aac", "wma"};
    static const char *kVideo[] = {"mp4", "mkv", "mov", "avi", "webm", "m4v", "ts", "m2ts"};
    static const char *kArchive[] = {"zip", "rar", "7z", "tar", "gz", "bz2", "xz", "tgz", "zst"};
    static const char *kSave[] = {"sav", "save"};
    static const char *kText[] = {"txt", "md", "log", "ini", "cfg", "conf", "json", "xml",
                                  "yaml", "yml", "csv", "sfo", "lua", "py", "sh", "bat"};
    static const char *kApp[] = {"pkg", "elf", "bin", "self", "prx", "sprx", "exe"};
    for (const char *ext : kImages)
        if (ends_with_ci(name, ext))
            return Kind::image;
    for (const char *ext : kMusic)
        if (ends_with_ci(name, ext))
            return Kind::music;
    for (const char *ext : kVideo)
        if (ends_with_ci(name, ext))
            return Kind::video;
    for (const char *ext : kArchive)
        if (ends_with_ci(name, ext))
            return Kind::archive;
    for (const char *ext : kSave)
        if (ends_with_ci(name, ext))
            return Kind::save;
    for (const char *ext : kText)
        if (ends_with_ci(name, ext))
            return Kind::text;
    for (const char *ext : kApp)
        if (ends_with_ci(name, ext))
            return Kind::app;
    return Kind::other;
}

const char *kind_label(Kind kind)
{
    switch (kind)
    {
    case Kind::folder:
        return lang::t("Dossier", "Folder");
    case Kind::image:
        return lang::t("Image", "Image");
    case Kind::music:
        return lang::t("Audio", "Audio");
    case Kind::video:
        return lang::t("Vidéo", "Video");
    case Kind::archive:
        return lang::t("Archive", "Archive");
    case Kind::save:
        return lang::t("Sauvegarde", "Save");
    case Kind::text:
        return lang::t("Texte", "Text");
    case Kind::app:
        return lang::t("Application", "Application");
    case Kind::other:
    default:
        return lang::t("Fichier", "File");
    }
}

std::string normalize_path(const std::string &path)
{
    std::string prefix;
    std::string rel;
    if (split_remote(path, prefix, rel))
        return rel == "/" ? prefix : prefix + rel;
    return normalize_plain(path);
}

std::string parent_path(const std::string &path)
{
    std::string prefix;
    std::string rel;
    if (split_remote(normalize_path(path), prefix, rel))
    {
        if (rel == "/")
            return prefix;
        const std::size_t slash = rel.rfind('/');
        if (slash == 0 || slash == std::string::npos)
            return prefix;
        return prefix + rel.substr(0, slash);
    }
    const std::string clean = normalize_plain(path);
    if (clean == "/")
        return "/";
    const std::size_t slash = clean.rfind('/');
    if (slash == std::string::npos || slash == 0)
        return "/";
    return clean.substr(0, slash);
}

std::string base_name(const std::string &path)
{
    const std::string clean = normalize_path(path);
    std::string prefix;
    std::string rel;
    if (split_remote(clean, prefix, rel))
    {
        if (rel == "/")
            return prefix.substr(prefix.find("://") + 3);
        const std::size_t slash = rel.rfind('/');
        return slash == std::string::npos ? rel : rel.substr(slash + 1);
    }
    if (clean == "/")
        return "/";
    const std::size_t slash = clean.rfind('/');
    return slash == std::string::npos ? clean : clean.substr(slash + 1);
}

std::string join_path(const std::string &dir, const std::string &name)
{
    const std::string base = normalize_path(dir);
    std::string prefix;
    std::string rel;
    if (split_remote(base, prefix, rel))
        return rel == "/" ? prefix + "/" + name : base + "/" + name;
    if (base == "/")
        return "/" + name;
    return base + "/" + name;
}

bool is_inside(const std::string &child, const std::string &parent)
{
    const std::string a = normalize_path(child);
    const std::string b = normalize_path(parent);
    const bool a_remote = remote::is_remote_uri(a);
    const bool b_remote = remote::is_remote_uri(b);
    if (a_remote != b_remote)
        return false;
    if (b_remote)
    {
        if (a == b)
            return true;
        return a.size() > b.size() && a.compare(0, b.size(), b) == 0 && a[b.size()] == '/';
    }
    if (b == "/")
        return true;
    if (a == b)
        return true;
    return a.size() > b.size() && a.compare(0, b.size(), b) == 0 && a[b.size()] == '/';
}

bool exists(const std::string &path)
{
    const std::string clean = normalize_path(path);
    if (remote::is_remote_uri(clean))
    {
        remote::Config config;
        std::string rel;
        std::string error;
        if (!remote::parse_uri(clean, config, rel))
            return false;
        remote::RemoteStat info;
        return remote::stat(config, rel, info, error);
    }
    struct stat st
    {
    };
    return lstat(clean.c_str(), &st) == 0;
}

bool path_is_dir(const std::string &path)
{
    const std::string clean = normalize_path(path);
    if (remote::is_remote_uri(clean))
    {
        remote::Config config;
        std::string rel;
        std::string error;
        if (!remote::parse_uri(clean, config, rel))
            return false;
        remote::RemoteStat info;
        return remote::stat(config, rel, info, error) && info.dir;
    }
    struct stat st
    {
    };
    return stat(clean.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

std::vector<Place> discover_places()
{
    std::vector<Place> places;
#ifdef __PROSPERO__
    add_place(places, "/data", lang::t("Stockage interne", "Internal storage"), false, true);
    add_place(places, "/", lang::t("Racine PS5", "PS5 root"), false, true);
    add_place(places, "/user", lang::t("Utilisateur", "User"), false, false);
    add_place(places, "/user/home", lang::t("Sauvegardes utilisateur", "User saves"), false, false);
    for (int i = 0; i < 8; ++i)
    {
        char path[32];
        char name[32];
        std::snprintf(path, sizeof(path), "/mnt/usb%d", i);
        std::snprintf(name, sizeof(name), lang::t("Clé USB %d", "USB drive %d"), i + 1);
        add_place(places, path, name, true, true);
    }
    for (int i = 0; i < 8; ++i)
    {
        char path[32];
        char name[32];
        std::snprintf(path, sizeof(path), "/mnt/ext%d", i);
        std::snprintf(name, sizeof(name), lang::t("Disque externe %d", "External drive %d"), i + 1);
        add_place(places, path, name, true, true);
    }
    add_place(places, "/download0", lang::t("Zone application", "Application zone"), false, false);
    add_place(places, "/app0", lang::t("Application", "Application"), false, false);
#else
    if (const char *root = std::getenv("PS5_EXPLORER_ROOT"))
    {
        if (root[0] != '\0')
            add_place(places, normalize_path(root), lang::t("Dossier de test", "Test folder"), false, true);
    }
    if (places.empty())
    {
        if (const char *home = std::getenv("HOME"))
            add_place(places, normalize_path(home), lang::t("Dossier personnel", "Home folder"), false, true);
    }
    if (const char *roots = std::getenv("PS5_EXPLORER_ROOTS"))
    {
        std::string list = roots;
        std::size_t at = 0;
        while (at < list.size())
        {
            const std::size_t colon = list.find(':', at);
            const std::string part = list.substr(at, colon == std::string::npos ? std::string::npos
                                                                                 : colon - at);
            if (!part.empty())
            {
                add_place(places, normalize_path(part), base_name(part).c_str(), true, true);
                if (!places.empty())
                    places.back().name = base_name(part);
            }
            if (colon == std::string::npos)
                break;
            at = colon + 1;
        }
    }
#endif
    remote::reload();
    for (const remote::Config &config : remote::configs())
        places.push_back({remote::root_uri(config), config.name, false, true});
    return places;
}

#ifdef __PROSPERO__
namespace
{
bool space_from_result_file(const std::string &path, SpaceInfo &out)
{
    static const char *kCandidates[] = {
        "/download0/hui/space.txt",
        "/mnt/sandbox/PPSA99012_000/download0/hui/space.txt",
        "/data/dark-explorer-space.txt",
    };
    std::size_t best_length = 0;
    bool found = false;
    SpaceInfo best;
    for (const char *candidate : kCandidates)
    {
        std::FILE *file = std::fopen(candidate, "r");
        if (file == nullptr)
            continue;
        char line[384];
        while (std::fgets(line, sizeof(line), file) != nullptr)
        {
            char entry[256];
            unsigned long long free_bytes = 0;
            unsigned long long total_bytes = 0;
            if (std::sscanf(line, "%255s %llu %llu", entry, &free_bytes, &total_bytes) != 3 ||
                total_bytes == 0)
                continue;
            const std::size_t length = std::strlen(entry);
            const bool matches =
                path == entry ||
                (length == 1 && entry[0] == '/') ||
                (path.size() > length && path.compare(0, length, entry) == 0 &&
                 path[length] == '/');
            if (!matches || length < best_length)
                continue;
            best_length = length;
            best.free = static_cast<std::uint64_t>(free_bytes);
            best.total = static_cast<std::uint64_t>(total_bytes);
            best.ok = true;
            found = true;
        }
        std::fclose(file);
        if (found)
            break;
    }
    if (found)
        out = best;
    return found;
}
} // namespace
#endif

SpaceInfo space_info(const std::string &path)
{
    SpaceInfo info;
    if (remote::is_remote_uri(normalize_path(path)))
        return info;
#ifdef __PROSPERO__
    // The helper payload (space_helper.elf, launched through elfldr) writes
    // PATH FREE TOTAL lines; the app just reads the result file. Direct
    // statvfs/statfs calls crash the native app on firmware 4.xx.
    (void)space_from_result_file(path, info);
#else
    struct statvfs st
    {
    };
    if (statvfs(path.c_str(), &st) != 0)
        return info;
    info.total = static_cast<std::uint64_t>(st.f_blocks) * static_cast<std::uint64_t>(st.f_frsize);
    info.free = static_cast<std::uint64_t>(st.f_bavail) * static_cast<std::uint64_t>(st.f_frsize);
    info.ok = true;
#endif
    return info;
}

bool list_dir(const std::string &path, std::vector<Entry> &out, std::string &error)
{
    out.clear();
    error.clear();
    const std::string clean = normalize_path(path);
    if (remote::is_remote_uri(clean))
    {
        remote::Config config;
        std::string rel;
        if (!remote::parse_uri(clean, config, rel))
        {
            error = lang::t("Connexion réseau introuvable", "Network connection not found");
            return false;
        }
        std::vector<remote::RemoteEntry> rows;
        if (!remote::list_dir(config, rel, rows, error))
            return false;
        for (remote::RemoteEntry &row : rows)
        {
            if (row.name.empty() || row.name == "." || row.name == "..")
                continue;
            Entry entry;
            entry.name = row.name;
            entry.path = join_path(clean, row.name);
            entry.dir = row.dir;
            entry.size = row.dir ? 0 : row.size;
            entry.mtime = row.mtime;
            entry.kind = classify(entry.name, entry.dir);
            out.push_back(std::move(entry));
        }
    }
    else
    {
        DIR *dir = opendir(clean.c_str());
        if (dir == nullptr)
        {
            error = lang::t("Impossible d'ouvrir le dossier : ", "Cannot open folder: ") + errno_text();
            return false;
        }
        for (;;)
        {
            errno = 0;
            struct dirent *item = readdir(dir);
            if (item == nullptr)
                break;
            if (std::strcmp(item->d_name, ".") == 0 || std::strcmp(item->d_name, "..") == 0)
                continue;
            Entry entry;
            entry.name = item->d_name;
            entry.path = join_path(clean, entry.name);
            struct stat st
            {
            };
            if (lstat(entry.path.c_str(), &st) != 0)
                continue;
            entry.dir = S_ISDIR(st.st_mode);
            entry.symlink = S_ISLNK(st.st_mode);
            entry.size = static_cast<std::uint64_t>(st.st_size > 0 ? st.st_size : 0);
            entry.mtime = static_cast<std::int64_t>(st.st_mtime);
            entry.kind = classify(entry.name, entry.dir);
            out.push_back(std::move(entry));
        }
        closedir(dir);
    }
    std::sort(out.begin(), out.end(), [](const Entry &a, const Entry &b)
              {
                  if (a.dir != b.dir)
                      return a.dir;
                  std::size_t i = 0;
                  const std::size_t count = std::min(a.name.size(), b.name.size());
                  while (i < count)
                  {
                      const unsigned char ca = static_cast<unsigned char>(a.name[i]);
                      const unsigned char cb = static_cast<unsigned char>(b.name[i]);
                      const unsigned char la = (ca >= 'A' && ca <= 'Z') ? ca + 32 : ca;
                      const unsigned char lb = (cb >= 'A' && cb <= 'Z') ? cb + 32 : cb;
                      if (la != lb)
                          return la < lb;
                      ++i;
                  }
                  if (a.name.size() != b.name.size())
                      return a.name.size() < b.name.size();
                  return a.name < b.name;
              });
    return true;
}

bool stat_entry(const std::string &path, Entry &out, std::string &error)
{
    error.clear();
    const std::string clean = normalize_path(path);
    if (remote::is_remote_uri(clean))
    {
        remote::Config config;
        std::string rel;
        if (!remote::parse_uri(clean, config, rel))
        {
            error = lang::t("Connexion réseau introuvable", "Network connection not found");
            return false;
        }
        remote::RemoteStat info;
        if (!remote::stat(config, rel, info, error))
            return false;
        out.name = base_name(clean);
        out.path = clean;
        out.dir = info.dir;
        out.symlink = false;
        out.size = info.dir ? 0 : info.size;
        out.mtime = info.mtime;
        out.kind = classify(out.name, out.dir);
        return true;
    }
    struct stat st
    {
    };
    if (lstat(clean.c_str(), &st) != 0)
    {
        error = errno_text();
        return false;
    }
    out.name = base_name(clean);
    out.path = clean;
    out.dir = S_ISDIR(st.st_mode);
    out.symlink = S_ISLNK(st.st_mode);
    out.size = static_cast<std::uint64_t>(st.st_size > 0 ? st.st_size : 0);
    out.mtime = static_cast<std::int64_t>(st.st_mtime);
    out.kind = classify(out.name, out.dir);
    return true;
}

std::string unique_destination(const std::string &dir, const std::string &name, bool is_dir)
{
    if (!exists(join_path(dir, name)))
        return name;
    std::string stem = name;
    std::string extension;
    if (!is_dir)
    {
        const std::size_t dot = name.rfind('.');
        if (dot != std::string::npos && dot > 0)
        {
            stem = name.substr(0, dot);
            extension = name.substr(dot);
        }
    }
    for (int n = 2; n < 10000; ++n)
    {
        const std::string candidate = stem + " (" + std::to_string(n) + ")" + extension;
        if (!exists(join_path(dir, candidate)))
            return candidate;
    }
    return name;
}

bool make_directory(const std::string &dir, const std::string &name, std::string &out_path,
                    std::string &error)
{
    error.clear();
    if (!valid_name(name))
    {
        error = lang::t("Nom de dossier invalide", "Invalid folder name");
        return false;
    }
    const std::string path = join_path(dir, name);
    if (exists(path))
    {
        error = lang::t("Ce nom existe déjà", "This name already exists");
        return false;
    }
    if (remote::is_remote_uri(path))
    {
        remote::Config config;
        std::string rel;
        if (!remote::parse_uri(path, config, rel))
        {
            error = lang::t("Connexion réseau introuvable", "Network connection not found");
            return false;
        }
        if (!remote::make_dir(config, rel, error))
        {
            error = lang::t("Création impossible : ", "Cannot create: ") + error;
            return false;
        }
        out_path = path;
        return true;
    }
    if (mkdir(path.c_str(), 0755) != 0)
    {
        error = lang::t("Création impossible : ", "Cannot create: ") + errno_text();
        return false;
    }
    out_path = path;
    return true;
}

bool rename_entry(const std::string &source, const std::string &new_name, std::string &out_path,
                  std::string &error)
{
    error.clear();
    if (!valid_name(new_name))
    {
        error = lang::t("Nom invalide", "Invalid name");
        return false;
    }
    const std::string clean = normalize_path(source);
    const std::string dst = join_path(parent_path(clean), new_name);
    if (dst == clean)
    {
        out_path = dst;
        return true;
    }
    if (exists(dst))
    {
        error = lang::t("Ce nom existe déjà", "This name already exists");
        return false;
    }
    if (remote::is_remote_uri(clean))
    {
        remote::Config from_config;
        remote::Config to_config;
        std::string from_rel;
        std::string to_rel;
        if (!remote::parse_uri(clean, from_config, from_rel) ||
            !remote::parse_uri(dst, to_config, to_rel) || from_config.id != to_config.id)
        {
            error = lang::t("Connexion réseau introuvable", "Network connection not found");
            return false;
        }
        if (!remote::rename_path(from_config, from_rel, to_rel, error))
        {
            error = lang::t("Renommage impossible : ", "Cannot rename: ") + error;
            return false;
        }
        out_path = dst;
        return true;
    }
    if (rename(clean.c_str(), dst.c_str()) != 0)
    {
        error = lang::t("Renommage impossible : ", "Cannot rename: ") + errno_text();
        return false;
    }
    out_path = dst;
    return true;
}

void tree_stats(const std::string &path, TreeStats &stats)
{
    stat_tree(path, stats, 0);
}

std::string destination_problem(const std::vector<std::string> &sources, bool move,
                                const std::string &dest_dir)
{
    if (sources.empty())
        return lang::t("Aucun élément sélectionné", "No items selected");
    const std::string clean_dest = normalize_path(dest_dir);
    if (!path_is_dir(clean_dest))
        return lang::t("Le dossier de destination n'existe plus", "Destination folder no longer exists");
    const bool dest_remote = remote::is_remote_uri(clean_dest);
    for (const std::string &source : sources)
    {
        const std::string clean = normalize_path(source);
        if (!exists(clean))
            return lang::t("Un élément source n'existe plus", "A source item no longer exists");
        if (is_inside(clean_dest, clean))
            return lang::t("Un dossier ne peut pas être copié dans lui-même", "A folder cannot be copied into itself");
        if (remote::is_remote_uri(clean) && dest_remote)
        {
            remote::Config source_config;
            remote::Config dest_config;
            std::string source_rel;
            std::string dest_rel;
            const bool parsed = remote::parse_uri(clean, source_config, source_rel) &&
                                remote::parse_uri(clean_dest, dest_config, dest_rel);
            if (!parsed || source_config.protocol != dest_config.protocol || !move)
                return lang::t("Copie entre deux serveurs réseau non prise en charge", "Copy between two network servers is not supported");
            if (source_config.id != dest_config.id)
                return lang::t("Déplacement entre deux serveurs réseau non pris en charge", "Move between two network servers is not supported");
        }
        if (move && parent_path(clean) == clean_dest)
            return lang::t("Les éléments sont déjà dans ce dossier", "Items are already in this folder");
    }
    return {};
}

Job::~Job()
{
    cancel();
    if (worker_started_)
    {
        (void)pthread_join(worker_, nullptr);
        worker_started_ = false;
    }
}

bool Job::start(JobType type, std::vector<std::string> sources, const std::string &dest_dir)
{
    if (sources.empty())
        return false;
    if (type == JobType::remove)
    {
        for (const std::string &source : sources)
        {
            const std::string clean = normalize_path(source);
            if (!exists(clean) || clean == "/")
                return false;
            if (remote::is_remote_uri(clean))
            {
                remote::Config config;
                std::string rel;
                if (!remote::parse_uri(clean, config, rel) || rel == "/")
                    return false;
            }
        }
    }
    else if (!destination_problem(sources, type == JobType::move, dest_dir).empty())
    {
        return false;
    }
    cancel();
    if (worker_started_)
    {
        (void)pthread_join(worker_, nullptr);
        worker_started_ = false;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        progress_ = {};
        progress_.active = true;
        progress_.type = type;
        progress_.destination = dest_dir;
        const std::size_t count = sources.size();
        if (type == JobType::move)
        {
            progress_.title =
                count == 1 ? lang::t("Déplacement de 1 élément", "Moving 1 item")
                           : lang::ts("Déplacement de ", "Moving ") + std::to_string(count) +
                                 lang::t(" éléments", " items");
        }
        else if (type == JobType::copy)
        {
            progress_.title =
                count == 1 ? lang::t("Copie de 1 élément", "Copying 1 item")
                           : lang::ts("Copie de ", "Copying ") + std::to_string(count) +
                                 lang::t(" éléments", " items");
        }
        else
        {
            progress_.title =
                count == 1 ? lang::t("Suppression de 1 élément", "Deleting 1 item")
                           : lang::ts("Suppression de ", "Deleting ") + std::to_string(count) +
                                 lang::t(" éléments", " items");
        }
    }
    cancel_.store(false);
    job_type_ = type;
    job_sources_ = std::move(sources);
    job_dest_ = dest_dir;
    // The native app's default thread stack is too small for recursive copies
    // and the copy buffer on firmware 4.xx: reserve 1 MiB explicitly.
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) != 0)
        return false;
    (void)pthread_attr_setstacksize(&attributes, 1024 * 1024);
    const int created = pthread_create(&worker_, &attributes, &Job::thread_entry, this);
    (void)pthread_attr_destroy(&attributes);
    if (created != 0)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        progress_.done = true;
        progress_.active = false;
        progress_.failed = true;
        progress_.error = lang::t("Impossible de démarrer le thread de copie", "Unable to start copy thread");
        return false;
    }
    worker_started_ = true;
    return true;
}

void Job::cancel()
{
    cancel_.store(true);
}

JobProgress Job::snapshot() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return progress_;
}

bool Job::finished() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return progress_.done;
}

void Job::reap()
{
    if (worker_started_)
    {
        (void)pthread_join(worker_, nullptr);
        worker_started_ = false;
    }
}

void Job::set_error(const std::string &message)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (progress_.error.empty())
        progress_.error = message;
}

void *Job::thread_entry(void *self)
{
    static_cast<Job *>(self)->run();
    return nullptr;
}

void Job::run()
{
    const JobType type = job_type_;
    const std::vector<std::string> &sources = job_sources_;
    const std::string dest_dir = normalize_path(job_dest_);
    Worker worker;
    worker.mutex = &mutex_;
    worker.progress = &progress_;
    worker.cancel = &cancel_;

    // Measure first so the progress bar and the item counter are honest.
    TreeStats total;
    for (const std::string &source : sources)
        stat_tree(normalize_path(source), total, 0);
    worker.update(
        [&](JobProgress &p)
        {
            p.bytes_total = total.bytes;
            p.items_total = total.files + total.folders;
            p.current = lang::t("Analyse...", "Scanning...");
        });

    if (type == JobType::remove)
    {
        for (const std::string &source : sources)
        {
            if (worker.stopped() || !remove_tracked(worker, normalize_path(source), 0))
                break;
        }
    }
    else
    {
        const bool dest_remote = remote::is_remote_uri(dest_dir);
        for (const std::string &source : sources)
        {
            if (worker.stopped())
                break;
            const std::string clean = normalize_path(source);
            const bool src_remote = remote::is_remote_uri(clean);
            bool is_dir = false;
            if (src_remote)
            {
                remote::Config config;
                std::string rel;
                std::string error;
                remote::RemoteStat info;
                if (!remote::parse_uri(clean, config, rel) ||
                    !remote::stat(config, rel, info, error))
                {
                    worker.fail(clean + " : " + (error.empty() ? lang::t("introuvable", "not found") : error));
                    break;
                }
                is_dir = info.dir;
            }
            else
            {
                struct stat st
                {
                };
                if (lstat(clean.c_str(), &st) != 0)
                {
                    worker.fail(clean + " : " + errno_text());
                    break;
                }
                is_dir = S_ISDIR(st.st_mode);
            }
            const std::string name = unique_destination(dest_dir, base_name(clean), is_dir);
            const std::string dst = join_path(dest_dir, name);
            if (type == JobType::move)
            {
                if (src_remote && dest_remote)
                {
                    remote::Config from_config;
                    remote::Config to_config;
                    std::string from_rel;
                    std::string to_rel;
                    std::string error;
                    if (!remote::parse_uri(clean, from_config, from_rel) ||
                        !remote::parse_uri(dst, to_config, to_rel))
                    {
                        worker.fail(clean + lang::t(" : connexion réseau introuvable", " : network connection not found"));
                        break;
                    }
                    if (from_config.id == to_config.id)
                    {
                        if (!remote::rename_path(from_config, from_rel, to_rel, error))
                        {
                            worker.fail(clean + " : " + error);
                            break;
                        }
                        TreeStats moved;
                        stat_tree(dst, moved, 0);
                        const std::uint64_t bytes = moved.bytes;
                        const std::uint64_t items = moved.files + moved.folders;
                        worker.update(
                            [&](JobProgress &p)
                            {
                                p.bytes_done += bytes;
                                p.items_done += items;
                                p.current = name;
                            });
                        continue;
                    }
                }
                if (!src_remote && !dest_remote)
                {
                    if (rename(clean.c_str(), dst.c_str()) == 0)
                    {
                        TreeStats moved;
                        stat_tree(dst, moved, 0);
                        const std::uint64_t bytes = moved.bytes;
                        const std::uint64_t items = moved.files + moved.folders;
                        worker.update(
                            [&](JobProgress &p)
                            {
                                p.bytes_done += bytes;
                                p.items_done += items;
                                p.current = name;
                            });
                        continue;
                    }
                    if (errno != EXDEV)
                    {
                        worker.fail(clean + " : " + errno_text());
                        break;
                    }
                }
                // Different filesystem or local/network boundary: copy then delete.
                if (!copy_tracked(worker, clean, dst, 0))
                {
                    remove_any_raw(dst, 0);
                    break;
                }
                if (!remove_any_raw(clean, 0))
                {
                    worker.fail(clean + lang::t(" : suppression de la source impossible", " : cannot delete source"));
                    remove_any_raw(dst, 0);
                    break;
                }
            }
            else if (!copy_tracked(worker, clean, dst, 0))
            {
                remove_any_raw(dst, 0);
                break;
            }
        }
    }

    remote::cleanup_thread();
    std::lock_guard<std::mutex> lock(mutex_);
    progress_.done = true;
    progress_.active = false;
    progress_.cancelled = cancel_.load();
    progress_.failed = !progress_.cancelled && !progress_.error.empty();
}
} // namespace hui::fsx
