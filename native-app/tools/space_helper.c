// dark-explorer disk-space probe payload.
// Runs through elfldr (port 9021) outside the native app process: the app's
// direct statvfs/statfs calls crash on firmware 4.xx, while a payload is fine.
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <unistd.h>

static void write_result(const char *path, const char *body, size_t length)
{
    char temporary[256];
    if (snprintf(temporary, sizeof(temporary), "%s.tmp", path) >= (int)sizeof(temporary))
        return;
    int fd = open(temporary, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        return;
    size_t done = 0;
    while (done < length)
    {
        ssize_t put = write(fd, body + done, length - done);
        if (put <= 0)
            break;
        done += (size_t)put;
    }
    close(fd);
    if (done == length)
        rename(temporary, path);
    else
        unlink(temporary);
}

int main(void)
{
    static const char *paths[] = {
        "/data", "/", "/user", "/mnt/usb0", "/mnt/usb1", "/mnt/usb2", "/mnt/usb3",
        "/mnt/usb4", "/mnt/usb5", "/mnt/usb6", "/mnt/usb7", "/mnt/ext0", "/mnt/ext1",
        "/mnt/ext2", "/mnt/ext3", "/mnt/ext4", "/mnt/ext5", "/mnt/ext6", "/mnt/ext7",
    };
    char body[4096];
    size_t used = 0;
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i)
    {
        struct statfs info;
        memset(&info, 0, sizeof(info));
        if (statfs(paths[i], &info) != 0 || info.f_blocks == 0)
            continue;
        uint64_t block = info.f_bsize > 0 ? (uint64_t)info.f_bsize : 4096u;
        uint64_t total = (uint64_t)info.f_blocks * block;
        int64_t available = info.f_bavail > 0 ? info.f_bavail : info.f_bfree;
        uint64_t free_bytes = (available > 0 ? (uint64_t)available : 0u) * block;
        if (used + 96 >= sizeof(body))
            break;
        int written = snprintf(body + used, sizeof(body) - used, "%s %llu %llu\n", paths[i],
                               (unsigned long long)free_bytes, (unsigned long long)total);
        if (written > 0)
            used += (size_t)written;
    }
    // Primary: the native app's sandbox, reachable from a payload with root.
    write_result("/mnt/sandbox/PPSA99012_000/download0/hui/space.txt", body, used);
    // Secondary locations for other loader/sandbox layouts.
    write_result("/download0/hui/space.txt", body, used);
    write_result("/data/dark-explorer-space.txt", body, used);
    return 0;
}
