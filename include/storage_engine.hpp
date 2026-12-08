#pragma once

#include "record.hpp"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace storage {

struct KeyDirEntry {
    uint64_t record_offset; // Byte offset of the 18-byte record header
    uint64_t val_offset;    // Byte offset of the value payload
    uint32_t val_size;      // Size of value in bytes
};

struct VerifyReport {
    bool is_healthy{true};
    uint64_t total_log_bytes{0};
    uint64_t total_records{0};
    uint64_t put_records{0};
    uint64_t delete_records{0};
    uint64_t active_keys{0};
    uint64_t corrupted_records{0};
    uint64_t active_bytes{0};
    std::vector<std::string> errors;
};

class StorageEngine {
public:
    StorageEngine();
    ~StorageEngine();

    StorageEngine(const StorageEngine&) = delete;
    StorageEngine& operator=(const StorageEngine&) = delete;

    // Creates data_dir and resets data.log (used by CLI 'init')
    static void init(const std::string& data_dir);

    // Verifies data.log integrity without modifying it
    static VerifyReport verify(const std::string& data_dir);

    // Opens data_dir (creating it if needed) and rebuilds KeyDir from data.log
    void open(const std::string& data_dir);

    // Flushes pending OS buffers to disk
    void sync();

    // Syncs and verifies the currently open storage directory
    VerifyReport verify();

    // Syncs and closes the log file
    void close();

    // Key-value operations
    bool put(uint64_t key, const std::string& value);
    bool get(uint64_t key, std::string& value);
    bool del(uint64_t key);

    // Inspection helpers
    size_t active_key_count() const { return keydir_.size(); }
    uint64_t current_log_size() const { return append_offset_; }
    const std::string& data_dir() const { return data_dir_; }
    bool is_corrupted() const { return corrupted_; }
    const std::string& corruption_error() const { return corruption_error_; }

private:
    void recover();
    void ensure_healthy() const;

    std::string data_dir_;
    std::string log_file_path_;
    int log_fd_{-1};
    uint64_t append_offset_{0};
    bool corrupted_{false};
    std::string corruption_error_;

    // In-memory index: uint64_t key -> disk location in data.log
    std::unordered_map<uint64_t, KeyDirEntry> keydir_;
};

} // namespace storage
