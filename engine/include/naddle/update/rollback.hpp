#pragma once

#include <filesystem>
#include <span>

namespace naddle::update {

// Backs up only explicitly named application files. Callers must never pass user-data paths.
[[nodiscard]] bool create_rollback_snapshot(const std::filesystem::path& application_directory,
                                            const std::filesystem::path& snapshot_directory,
                                            std::span<const std::filesystem::path> files) noexcept;

// Restores the explicitly recorded application files from a valid snapshot.
[[nodiscard]] bool restore_rollback_snapshot(const std::filesystem::path& application_directory,
                                              const std::filesystem::path& snapshot_directory) noexcept;

}  // namespace naddle::update
