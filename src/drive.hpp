// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace fd {

struct DosError : std::runtime_error {
    DosError(unsigned dos_code, const std::string &what)
        : std::runtime_error(what), code(dos_code) {}
    unsigned code;
};

struct DirEntry {
    std::string name; // 8.3, upper case
    std::uint8_t attributes = 0x20;
    std::uint32_t size = 0;
    std::uint16_t time = 0, date = 0;
};

// The guest's drives. The game directory is only ever read; files opened for
// writing are copied to the state directory first, and the state copy then
// hides the original. Without a state directory the drive is read-only.
//
// C:\F14GOLD is the working directory. D: contains the read-only CD.
class Drive {
  public:
    Drive(std::filesystem::path game, std::filesystem::path state, std::filesystem::path cd);

    std::string resolve(std::string_view dos_path) const;
    static constexpr std::string_view volume = "FD"; // label of the CD

    // Drives are counted from 0, A:. Only C: and D: exist.
    unsigned current() const { return current_; }
    void select(unsigned drive);
    bool present(unsigned drive) const { return drive == 2 || drive == 3; }
    // The current directory without drive and leading backslash.
    std::string directory(unsigned drive) const;
    void change_directory(std::string_view dos_path);

    bool exists(std::string_view dos_path) const;
    std::vector<std::uint8_t> load(std::string_view dos_path) const;
    DirEntry stat(std::string_view dos_path) const;
    std::vector<DirEntry> list(std::string_view pattern) const;
    void remove(std::string_view dos_path);
    void rename(std::string_view from, std::string_view to);

    // Host file descriptors, owned by the caller.
    int open(std::string_view dos_path, unsigned access);
    int create(std::string_view dos_path, bool exclusive);

  private:
    std::filesystem::path find(const std::string &name) const; // empty if absent
    std::filesystem::path writable(const std::string &name) const;
    // For drives with directories: where a resolved name is below one of the
    // host directories. Listings of the game and the CD are kept.
    std::filesystem::path descend(const std::filesystem::path &root, std::string_view rest,
                                  bool keep) const;
    std::filesystem::path locate(const std::string &name) const; // also a directory
    std::filesystem::path game_, state_, cd_;
    static constexpr std::string_view install = "C:\\F14GOLD";
    unsigned current_ = 2;
    std::string directories_[2]; // of C: and D:
    using Listing = std::map<std::string, std::filesystem::path>;
    mutable std::map<std::string, Listing> listings_;
    std::set<std::string> removed_;
};

bool wildcard_match(std::string_view pattern, std::string_view name);

} // namespace fd
