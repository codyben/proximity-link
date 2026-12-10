#pragma once
#include <proximitylink.h>
#include "manifest.hpp"
#include "transfer_ranges.hpp"
#include <filesystem>
#include <memory>
#include <set>

struct sqlite3;
namespace pl {
struct StoreError : std::runtime_error {
    int sqlite_code;
    StoreError(int code, const char* message) : std::runtime_error(message), sqlite_code(code) {}
};
struct TransferKey {
    Fingerprint peer;
    Id id;
    bool inbound;
    auto operator<=>(const TransferKey&) const = default;
};
struct ErasePayload {
    std::size_t size{};
    void operator()(std::uint8_t*) const noexcept;
};
struct Transfer {
    std::int64_t row{};
    Manifest manifest;
    unsigned state{}, chunk{};
    std::uint64_t committed{};
    unsigned result{};
    std::uint64_t generation{}, cursor{}, waiting_since{}, retire_after{};
    unsigned action{};
    bool reply{}, retained{};
    unsigned attempts{};
    TransferRanges received;
    std::unique_ptr<std::uint8_t[],ErasePayload> memory_body;
};
class Store {
    struct Statements;
    sqlite3* db_{};
    const bool ephemeral_;
    std::uint64_t test_memory_limit_{};
    std::unique_ptr<Statements> statements_;
    std::uint64_t next_prune_{};
    void execute(const char*);
    void insert_row(const TransferKey&, Transfer&, bool allocate, View initial);
    void reserve_body(const Transfer&, View initial);
    void reserve_memory(Transfer&, View initial);
    void update_row(Transfer&, unsigned state, unsigned chunk, std::uint64_t committed,
                    unsigned result, bool clear_body);
    std::int64_t body_block(const Transfer&, std::uint64_t block);
    void write_body(const Transfer&, std::uint64_t offset, View);
    void set_prefix(const Transfer&, std::uint64_t committed);
    pl_result stage_snapshot(Transfer&, pl_stream_read_fn, void*, bool try_compression);
    void resize_encoded_body(Transfer&, std::uint64_t size);
    void save_manifest(const Transfer&);
    template<class UseBlock> void read_decoded(const Transfer&, std::uint64_t first, std::uint64_t last,
                                               UseBlock&&);
public:
    std::map<TransferKey,Transfer> transfers;
    Store(const std::filesystem::path&,const Fingerprint&);
    ~Store();
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;
    void insert(const TransferKey&, Transfer&, bool allocate, View initial);
    void accept(Transfer&, unsigned chunk);
    pl_result snapshot(const TransferKey&, Transfer&, pl_stream_read_fn, void*, bool try_compression);
    void restrict_pages(unsigned);
    void load_policy(const Id&, std::set<Fingerprint>& verified, std::set<Fingerprint>& blocked);
    void persist_policy(const Id&, const Fingerprint&, bool verified, bool blocked);
    void prune();
    void update(Transfer&, unsigned state, unsigned chunk, std::uint64_t committed,
                unsigned result = 0, bool clear_body = false);
    void write(Transfer&, std::uint64_t offset, View bytes, std::uint64_t committed, bool ranges_changed);
    void acknowledge(Transfer&, std::uint64_t committed);
    void read(const Transfer&, std::uint64_t offset, std::span<std::uint8_t>);
    void read_original(const Transfer&, std::uint64_t offset, MutableView);
    Fingerprint digest(const Transfer&, Utf8Validator* = nullptr);
};
}
