// PS5 File Explorer - protocol backends used by remote.cpp.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "net/remote.hpp"

namespace hui::remote::detail
{
bool ftp_list(const Config &config, const std::string &rel, std::vector<RemoteEntry> &out,
              std::string &error);
bool ftp_stat(const Config &config, const std::string &rel, RemoteStat &out, std::string &error);
bool ftp_make_dir(const Config &config, const std::string &rel, std::string &error);
bool ftp_remove_file(const Config &config, const std::string &rel, std::string &error);
bool ftp_remove_dir(const Config &config, const std::string &rel, std::string &error);
bool ftp_rename(const Config &config, const std::string &from_rel, const std::string &to_rel,
                std::string &error);
std::unique_ptr<Reader> ftp_open_read(const Config &config, const std::string &rel,
                                      std::string &error);
std::unique_ptr<Writer> ftp_open_write(const Config &config, const std::string &rel,
                                       std::string &error);

bool smb_list(const Config &config, const std::string &rel, std::vector<RemoteEntry> &out,
              std::string &error);
bool smb_stat(const Config &config, const std::string &rel, RemoteStat &out, std::string &error);
bool smb_make_dir(const Config &config, const std::string &rel, std::string &error);
bool smb_remove_file(const Config &config, const std::string &rel, std::string &error);
bool smb_remove_dir(const Config &config, const std::string &rel, std::string &error);
bool smb_rename(const Config &config, const std::string &from_rel, const std::string &to_rel,
                std::string &error);
std::unique_ptr<Reader> smb_open_read(const Config &config, const std::string &rel,
                                      std::string &error);
std::unique_ptr<Writer> smb_open_write(const Config &config, const std::string &rel,
                                       std::string &error);

void ftp_cleanup_thread();
void smb_cleanup_thread();
} // namespace hui::remote::detail
