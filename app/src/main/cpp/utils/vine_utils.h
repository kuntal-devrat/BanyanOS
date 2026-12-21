#pragma once

// Small file, process and string helpers shared by the whole native engine.

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>
#include <sys/types.h>

namespace vine {

bool mkdirs(const std::string& path, mode_t mode = 0755);
bool path_exists(const std::string& path);
bool is_directory(const std::string& path);
bool is_regular_file(const std::string& path);

std::optional<std::string> read_file(const std::string& path);

std::optional<std::string> read_file_prefix(const std::string& path, size_t max_bytes);

bool write_file(const std::string& path, const std::string& contents, mode_t mode = 0644);

// Writes to a temporary file and renames it, so a crash never leaves half a file.
bool write_file_atomic(const std::string& path, const std::string& contents, mode_t mode = 0644);

bool append_file(const std::string& path, const std::string& contents);

int64_t file_size(const std::string& path);

// Creates a file of the given size that takes almost no disk space until it is written.
bool create_sparse_file(const std::string& path, uint64_t size_bytes);

// Copies while keeping holes, so a mostly empty image does not grow on copy. [progress] gets the bytes done.
bool copy_file_sparse(const std::string& src, const std::string& dst,
                      const std::function<void(uint64_t)>& progress = nullptr);

bool remove_recursive(const std::string& path);

bool clear_directory(const std::string& path);

int exec_wait(const std::vector<std::string>& args);

pid_t exec_async(const std::vector<std::string>& args);

// Runs a program and collects its output, killing it after [timeout_ms]. Output is cut at [max_bytes].
int exec_capture(const std::vector<std::string>& args, std::string* output,
                 int timeout_ms = 30000, size_t max_bytes = 262144);

// SIGTERM, then SIGKILL after [timeout_ms].
bool terminate_gracefully(pid_t pid, int timeout_ms = 5000);

// True when this CPU and kernel can run 32 bit ARM code.
bool host_supports_aarch32();

std::vector<std::string> host_abi_list();

long available_ram_mb();

bool kernel_has_filesystem(const std::string& name);

std::string find_executable(const std::string& name);

std::vector<std::string> split_lines(const std::string& text);

// Escapes tabs, newlines and backslashes, the same scheme as HelperProtocol.escape in Kotlin.
std::string escape_line(const std::string& text);
std::string unescape_line(const std::string& text);

std::vector<std::string> split_fields(const std::string& text, char sep);

std::string path_join(const std::string& a, const std::string& b);

// True when [path] is [root] or below it, after normalising "." and ".." parts.
bool path_is_within(const std::string& path, const std::string& root);

int64_t monotonic_ms();

}
