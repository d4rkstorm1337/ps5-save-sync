// PS5 File Explorer - real POSIX filesystem layer and background operations.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <pthread.h>
#include <string>
#include <vector>

namespace hui::fsx
{
enum class Kind : std::uint8_t
{
    folder,
    image,
    music,
    video,
    archive,
    save,
    text,
    app,
    other,
};
constexpr int kKinds = 9;

// A line of the directory listing.
struct Entry
{
    std::string name;
    std::string path;
    bool dir = false;
    bool symlink = false;
    std::uint64_t size = 0; // lstat size (files)
    std::int64_t mtime = 0; // unix seconds
    Kind kind = Kind::other;
    bool selected = false; // UI state, ignored by list_dir
};

// A root shown in the places rail.
struct Place
{
    std::string path;
    std::string name;
    bool removable = false;
    bool drive = true;
};

struct SpaceInfo
{
    std::uint64_t total = 0;
    std::uint64_t free = 0;
    bool ok = false;
};

Kind classify(const std::string &name, bool dir);
const char *kind_label(Kind kind);

// Path helpers (normalised, no trailing slash except "/").
std::string parent_path(const std::string &path);
std::string base_name(const std::string &path);
std::string join_path(const std::string &dir, const std::string &name);
std::string normalize_path(const std::string &path);
bool is_inside(const std::string &child, const std::string &parent);
bool exists(const std::string &path);
bool path_is_dir(const std::string &path);

// Places available on this machine.
std::vector<Place> discover_places();
SpaceInfo space_info(const std::string &path);

// Reads a directory, sorted by name with folders first.
bool list_dir(const std::string &path, std::vector<Entry> &out, std::string &error);
bool stat_entry(const std::string &path, Entry &out, std::string &error);

// Name helpers for copies and renames.
std::string unique_destination(const std::string &dir, const std::string &name, bool is_dir);
bool make_directory(const std::string &dir, const std::string &name, std::string &out_path,
                    std::string &error);
bool rename_entry(const std::string &source, const std::string &new_name, std::string &out_path,
                  std::string &error);

// Recursive stats for a single path. Never follows symlinks.
struct TreeStats
{
    std::uint64_t bytes = 0;
    std::uint64_t files = 0;
    std::uint64_t folders = 0;
};
void tree_stats(const std::string &path, TreeStats &stats);

// Asynchronous copy / move / remove shared with the UI thread.
enum class JobType : std::uint8_t
{
    copy,
    move,
    remove,
};

struct JobProgress
{
    bool active = false;
    bool done = false;
    bool failed = false;
    bool cancelled = false;
    JobType type = JobType::copy;
    std::string title;
    std::string destination;
    std::string current;
    std::uint64_t bytes_done = 0;
    std::uint64_t bytes_total = 0;
    std::uint64_t items_done = 0;
    std::uint64_t items_total = 0;
    std::string error;
};

// Why `dest_dir` cannot receive `sources`, or an empty string when it can.
std::string destination_problem(const std::vector<std::string> &sources, bool move,
                                const std::string &dest_dir);

class Job
{
  public:
    Job() = default;
    ~Job();
    Job(const Job &) = delete;
    Job &operator=(const Job &) = delete;

    bool start(JobType type, std::vector<std::string> sources, const std::string &dest_dir);
    void cancel();
    JobProgress snapshot() const;
    bool finished() const;
    void reap();

  private:
    static void *thread_entry(void *self);
    void run();
    void set_error(const std::string &message);

    pthread_t worker_{};
    bool worker_started_ = false;
    JobType job_type_ = JobType::copy;
    std::vector<std::string> job_sources_;
    std::string job_dest_;
    mutable std::mutex mutex_;
    JobProgress progress_;
    std::atomic<bool> cancel_{false};
};
} // namespace hui::fsx
