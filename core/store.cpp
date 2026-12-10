#include "store.hpp"
#include "security.hpp"
#include "pl_lz4.h"
#include <sqlite3.h>
#include <openssl/crypto.h>
#include <cstring>
#include <chrono>

namespace pl {
namespace {
constexpr std::uint64_t block_size = 65536;
constexpr auto max_compression_blocks = (64 * 1024 * 1024) / compression_block;
constexpr std::uint64_t compression_offer_overhead = 8; // Two CBOR field keys and their values.
constexpr std::uint64_t tombstone_retention = 7 * 24 * 60 * 60;
std::uint64_t wall_seconds() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
}
bool disposable(unsigned state, bool retained) {
    return state >= PL_VERIFIED && state <= PL_TRANSFER_CANCELLED && !retained;
}
class StreamingDigest {
    std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> ctx_{EVP_MD_CTX_new(),EVP_MD_CTX_free};
public:
    StreamingDigest() {
        require(ctx_ && EVP_DigestInit_ex(ctx_.get(),EVP_sha256(),nullptr) == 1,"initialize digest");
    }
    void update(View bytes) {
        require(EVP_DigestUpdate(ctx_.get(),bytes.data(),bytes.size()) == 1,"update digest");
    }
    Fingerprint finish() {
        Fingerprint hash{};
        unsigned length{};
        require(EVP_DigestFinal_ex(ctx_.get(),hash.data(),&length) == 1 && length == hash.size(),"finalize digest");
        return hash;
    }
};
class Statement {
    sqlite3_stmt* statement_{};
public:
    Statement(sqlite3* db, const char* sql) {
        auto status = sqlite3_prepare_v2(db,sql,-1,&statement_,nullptr);
        if (status != SQLITE_OK) throw StoreError(status,"prepare");
    }
    ~Statement() { sqlite3_finalize(statement_); }
    Statement(const Statement&) = delete;
    // Last step errors are reported by next(). Reset also releases a SELECT cursor.
    void reset() const noexcept { sqlite3_reset(statement_); }
    void bind(int i, std::int64_t value) const {
        const auto result = sqlite3_bind_int64(statement_,i,value);
        if (result != SQLITE_OK) throw StoreError(result,"bind integer");
    }
    void bind(int i, View bytes) const {
        const auto result = bytes.empty()
            ? sqlite3_bind_zeroblob(statement_,i,0)
            : sqlite3_bind_blob(statement_,i,bytes.data(),static_cast<int>(bytes.size()),SQLITE_TRANSIENT);
        if (result != SQLITE_OK) throw StoreError(result,"bind blob");
    }
    void bind_zeros(int i, std::uint64_t size) const {
        const auto result = sqlite3_bind_zeroblob64(statement_,i,size);
        if (result != SQLITE_OK) throw StoreError(result,"reserve blob");
    }
    bool next() const {
        const auto result = sqlite3_step(statement_);
        if (result != SQLITE_ROW && result != SQLITE_DONE) throw StoreError(result,"execute statement");
        return result == SQLITE_ROW;
    }
    std::int64_t integer(int i) const { return sqlite3_column_int64(statement_,i); }
    View bytes(int i) const {
        const auto* data = static_cast<const std::uint8_t*>(sqlite3_column_blob(statement_,i));
        return {data,static_cast<std::size_t>(sqlite3_column_bytes(statement_,i))};
    }
};
class Blob {
    sqlite3_blob* blob_{};
public:
    Blob(sqlite3* db, std::int64_t row, bool write) {
        const auto result = sqlite3_blob_open(db,"main","blocks","bytes",row,write,&blob_);
        if (result != SQLITE_OK) throw StoreError(result,"open staged bytes");
    }
    ~Blob() { if (blob_) sqlite3_blob_close(blob_); }
    Blob(const Blob&) = delete;
    void close() {
        const auto result = sqlite3_blob_close(blob_);
        blob_ = nullptr;
        if (result != SQLITE_OK) throw StoreError(result,"close staged bytes");
    }
    void write(std::uint64_t offset, View bytes) const {
        const auto result = sqlite3_blob_write(blob_,bytes.data(),static_cast<int>(bytes.size()),static_cast<int>(offset));
        if (result != SQLITE_OK) throw StoreError(result,"write staged bytes");
    }
    void read(std::uint64_t offset, std::span<std::uint8_t> bytes) const {
        const auto result = sqlite3_blob_read(blob_,bytes.data(),static_cast<int>(bytes.size()),static_cast<int>(offset));
        if (result != SQLITE_OK) throw StoreError(result,"read staged bytes");
    }
};
}
struct Store::Statements {
    Statement begin, commit, rollback, locate_block, checkpoint, clear_ranges, add_range;
    explicit Statements(sqlite3* db)
        : begin(db,"BEGIN IMMEDIATE"), commit(db,"COMMIT"), rollback(db,"ROLLBACK"),
          locate_block(db,"SELECT rowid FROM blocks WHERE transfer=? AND page=?"),
          checkpoint(db,"UPDATE transfers SET committed=? WHERE rowid=?"),
          clear_ranges(db,"DELETE FROM ranges WHERE transfer=?"),
          add_range(db,"INSERT INTO ranges VALUES(?,?,?)") {}
};
void Store::execute(const char* sql) {
    const auto result = sqlite3_exec(db_,sql,nullptr,nullptr,nullptr);
    if (result != SQLITE_OK) throw StoreError(result,"execute storage transaction");
}
void ErasePayload::operator()(std::uint8_t* bytes) const noexcept {
    OPENSSL_cleanse(bytes,size);
    delete[] bytes;
}
Store::Store(const std::filesystem::path& path,const Fingerprint& owner) : ephemeral_(path.empty()) {
    const auto filename = path.empty() ? std::u8string(u8":memory:") : path.u8string();
    const auto result = sqlite3_open_v2(reinterpret_cast<const char*>(filename.c_str()),&db_,
                                       SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_PRIVATECACHE,nullptr);
    try {
        if (result != SQLITE_OK) throw StoreError(result,"open storage");
        sqlite3_extended_result_codes(db_,0);
        sqlite3_limit(db_,SQLITE_LIMIT_LENGTH,65 * 1024 * 1024);
        execute("PRAGMA foreign_keys=ON; PRAGMA journal_mode=DELETE; PRAGMA synchronous=EXTRA;"
                "PRAGMA locking_mode=EXCLUSIVE; BEGIN EXCLUSIVE;"
                "PRAGMA max_page_count=98304; PRAGMA secure_delete=ON;"
                "CREATE TABLE IF NOT EXISTS storage_identity(version INTEGER PRIMARY KEY, fingerprint BLOB NOT NULL);"
                "CREATE TABLE IF NOT EXISTS transfers(rowid INTEGER PRIMARY KEY, peer BLOB NOT NULL,"
                "id BLOB NOT NULL, inbound INTEGER NOT NULL, manifest BLOB NOT NULL, state INTEGER NOT NULL,"
                "chunk INTEGER NOT NULL, committed INTEGER NOT NULL, result INTEGER NOT NULL,"
                "retire_after INTEGER NOT NULL DEFAULT 0,"
                "UNIQUE(peer,id,inbound));"
                "CREATE TABLE IF NOT EXISTS blocks(transfer INTEGER NOT NULL REFERENCES transfers(rowid) ON DELETE CASCADE,"
                "page INTEGER NOT NULL, bytes BLOB NOT NULL, UNIQUE(transfer,page));"
                "CREATE TABLE IF NOT EXISTS ranges(transfer INTEGER NOT NULL REFERENCES transfers(rowid) ON DELETE CASCADE,"
                "start INTEGER NOT NULL, end INTEGER NOT NULL, PRIMARY KEY(transfer,start));");
        execute("CREATE TABLE IF NOT EXISTS peer_policy(service BLOB NOT NULL, peer BLOB NOT NULL,"
                "verified INTEGER NOT NULL, blocked INTEGER NOT NULL, PRIMARY KEY(service,peer));");
        std::int64_t version = 0;
        {
            Statement query(db_,"SELECT version,fingerprint FROM storage_identity");
            if (query.next()) {
                version = query.integer(0);
                if (version != 5 || !std::ranges::equal(query.bytes(1),owner) ||
                    query.next())
                    throw StoreError(SQLITE_MISMATCH,"storage identity mismatch");
            }
        }
        if (!version) {
            Statement insert(db_,"INSERT INTO storage_identity VALUES(5,?)");
            insert.bind(1,owner);
            insert.next();
        }
        execute("COMMIT");
        prune();
        Statement query(db_,"SELECT rowid,peer,id,inbound,manifest,state,chunk,committed,result,"
                            "EXISTS(SELECT 1 FROM blocks WHERE transfer=transfers.rowid),retire_after FROM transfers");
        while (query.next()) {
            Reader peer{query.bytes(1)}, id{query.bytes(2)};
            TransferKey key{peer.array<32>(),id.array<16>(),query.integer(3) != 0};
            Transfer value;
            value.row = query.integer(0);
            value.manifest = decode_manifest(query.bytes(4));
            value.state = static_cast<unsigned>(query.integer(5));
            value.chunk = static_cast<unsigned>(query.integer(6));
            value.committed = static_cast<std::uint64_t>(query.integer(7));
            value.result = static_cast<unsigned>(query.integer(8));
            value.retained = query.integer(9) != 0;
            value.retire_after = static_cast<std::uint64_t>(query.integer(10));
            require(value.manifest.id == key.id && value.committed <= value.manifest.wire_size() &&
                    value.chunk <= 2048 && transfers.size() < 4096, "invalid stored transfer");
            Statement ranges(db_,"SELECT start,end FROM ranges WHERE transfer=? ORDER BY start");
            ranges.bind(1,value.row);
            while (ranges.next()) value.received.insert(ranges.integer(0),ranges.integer(1));
            transfers.emplace(key,std::move(value));
        }
        statements_ = std::make_unique<Statements>(db_);
    } catch (...) {
        sqlite3_close(db_);
        db_ = nullptr;
        throw;
    }
}
Store::~Store() {
    statements_.reset();
    sqlite3_close(db_);
}
void Store::insert_row(const TransferKey& key, Transfer& transfer, bool allocate, View initial) {
    Statement stmt(db_,"INSERT INTO transfers(peer,id,inbound,manifest,state,chunk,committed,result)"
                        " VALUES(?,?,?,?,?,?,?,?)");
    stmt.bind(1,key.peer); stmt.bind(2,key.id); stmt.bind(3,key.inbound);
    stmt.bind(4,encode_manifest(transfer.manifest)); stmt.bind(5,transfer.state);
    stmt.bind(6,transfer.chunk); stmt.bind(7,transfer.committed); stmt.bind(8,transfer.result);
    stmt.next();
    transfer.row = sqlite3_last_insert_rowid(db_);
    transfer.retained = allocate || !key.inbound;
    if (transfer.retained) reserve_body(transfer,initial);
}
void Store::reserve_body(const Transfer& t, View initial) {
    const auto size = t.manifest.wire_size();
    require(initial.empty() || initial.size() == size,"invalid initial size");
    std::uint64_t position = 0;
    do {
        const auto count = std::min(block_size,size-position);
        Statement stmt(db_,"INSERT INTO blocks VALUES(?,?,?)");
        stmt.bind(1,t.row);
        stmt.bind(2,position/block_size);
        if (initial.empty()) stmt.bind_zeros(3,count);
        else stmt.bind(3,initial.subspan(static_cast<std::size_t>(position),static_cast<std::size_t>(count)));
        stmt.next();
        position += count;
    } while (position < size);
}
std::int64_t Store::body_block(const Transfer& t, std::uint64_t page) {
    auto& stmt = statements_->locate_block;
    stmt.reset();
    stmt.bind(1,t.row);
    stmt.bind(2,page);
    if (!stmt.next()) throw StoreError(SQLITE_CORRUPT,"missing content block");
    const auto row = stmt.integer(0);
    stmt.reset();
    return row;
}
void Store::reserve_memory(Transfer& t, View initial) {
    const auto size = static_cast<std::size_t>(t.manifest.wire_size());
    require(initial.empty() || initial.size() == size,"invalid initial size");
    if (test_memory_limit_) {
        auto requested = t.manifest.wire_size();
        for (const auto& [key,entry] : transfers)
            if (entry.memory_body) requested += entry.memory_body.get_deleter().size;
        if (requested > test_memory_limit_) throw StoreError(SQLITE_FULL,"simulated staging capacity");
    }
    if (!size) return;
    std::unique_ptr<std::uint8_t[],ErasePayload> body(new std::uint8_t[size],ErasePayload{size});
    if (!initial.empty()) std::memcpy(body.get(),initial.data(),size);
    t.memory_body = std::move(body);
}
void Store::write_body(const Transfer& t, std::uint64_t offset, View bytes) {
    const auto size = t.manifest.wire_size();
    require(offset <= size && bytes.size() <= size-offset,"out-of-bounds write");
    if (ephemeral_) {
        if (!bytes.empty()) {
            require(static_cast<bool>(t.memory_body),"missing staged bytes");
            std::memcpy(t.memory_body.get()+offset,bytes.data(),bytes.size());
        }
        return;
    }
    while (!bytes.empty()) {
        const auto local = offset % block_size;
        const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(block_size-local,bytes.size()));
        Blob blob(db_,body_block(t,offset/block_size),true);
        blob.write(local,bytes.first(n));
        blob.close();
        bytes = bytes.subspan(n);
        offset += n;
    }
}
void Store::insert(const TransferKey& key, Transfer& t, bool allocate, View initial) {
    if (ephemeral_) {
        const bool retain = allocate || !key.inbound;
        if (retain) reserve_memory(t,initial);
        t.retained = retain;
        return;
    }
    execute("BEGIN IMMEDIATE");
    try {
        insert_row(key,t,allocate,initial);
        execute("COMMIT");
    } catch (...) {
        sqlite3_exec(db_,"ROLLBACK",nullptr,nullptr,nullptr);
        throw;
    }
}
void Store::accept(Transfer& t, unsigned chunk) {
    if (ephemeral_) {
        reserve_memory(t,{});
        t.chunk = chunk;
        t.state = PL_TRANSFERRING;
        t.retained = true;
        return;
    }
    execute("BEGIN IMMEDIATE");
    try {
        reserve_body(t,{});
        Statement stmt(db_,"UPDATE transfers SET state=?,chunk=? WHERE rowid=?");
        stmt.bind(1,PL_TRANSFERRING); stmt.bind(2,chunk); stmt.bind(3,t.row); stmt.next();
        execute("COMMIT");
        t.chunk = chunk;
        t.state = PL_TRANSFERRING;
        t.retained = true;
    } catch (...) {
        sqlite3_exec(db_,"ROLLBACK",nullptr,nullptr,nullptr);
        throw;
    }
}
void Store::update(Transfer& t, unsigned state, unsigned chunk, std::uint64_t committed,
                   unsigned result, bool clear_body) {
    const auto previous_retirement = t.retire_after;
    if (!t.retire_after && disposable(state,clear_body ? false : t.retained))
        t.retire_after = wall_seconds()+tombstone_retention;
    try { if (!ephemeral_) update_row(t,state,chunk,committed,result,clear_body); }
    catch (...) { t.retire_after = previous_retirement; throw; }
    t.state = state; t.chunk = chunk; t.committed = committed; t.result = result;
    if (clear_body) {
        t.memory_body.reset();
        t.retained = false;
    }
}
void Store::update_row(Transfer& t, unsigned state, unsigned chunk, std::uint64_t committed,
                       unsigned result, bool clear_body) {
    const bool remove = clear_body && t.retained;
    if (remove) execute("BEGIN IMMEDIATE");
    try {
        Statement stmt(db_,"UPDATE transfers SET state=?,chunk=?,committed=?,result=?,retire_after=? WHERE rowid=?");
        stmt.bind(1,state); stmt.bind(2,chunk); stmt.bind(3,committed);
        stmt.bind(4,result); stmt.bind(5,t.retire_after); stmt.bind(6,t.row); stmt.next();
        if (remove) {
            Statement content(db_,"DELETE FROM blocks WHERE transfer=?");
            content.bind(1,t.row); content.next();
            execute("COMMIT");
        }
    } catch (...) {
        if (remove) sqlite3_exec(db_,"ROLLBACK",nullptr,nullptr,nullptr);
        throw;
    }
}
void Store::prune() {
    const auto now = wall_seconds();
    if (now < next_prune_) return;
    if (!ephemeral_) {
        Statement remove(db_,"DELETE FROM transfers WHERE retire_after>0 AND retire_after<=? "
                             "AND state BETWEEN 5 AND 7 "
                             "AND NOT EXISTS(SELECT 1 FROM blocks WHERE transfer=transfers.rowid)");
        remove.bind(1,now);
        remove.next();
    }
    std::erase_if(transfers,[&](const auto& row) {
        const auto& t = row.second;
        return disposable(t.state,t.retained) && t.retire_after && t.retire_after <= now;
    });
    next_prune_ = now + 60;
}
void Store::set_prefix(const Transfer& t, std::uint64_t committed) {
    auto& stmt = statements_->checkpoint;
    stmt.reset();
    stmt.bind(1,committed);
    stmt.bind(2,t.row);
    stmt.next();
}
void Store::acknowledge(Transfer& t, std::uint64_t committed) {
    if (!ephemeral_) set_prefix(t,committed);
    t.committed = committed;
}
void Store::write(Transfer& t, std::uint64_t offset, View bytes, std::uint64_t committed,
                  bool ranges_changed) {
    if (ephemeral_) {
        write_body(t,offset,bytes);
        t.committed = committed;
        return;
    }
    statements_->begin.reset();
    statements_->begin.next();
    try {
        write_body(t,offset,bytes);
        if (ranges_changed) {
            auto& remove = statements_->clear_ranges;
            remove.reset();
            remove.bind(1,t.row);
            remove.next();
            auto& add = statements_->add_range;
            for (const auto& [start,end] : t.received) {
                add.reset();
                add.bind(1,t.row);
                add.bind(2,start);
                add.bind(3,end);
                add.next();
            }
        }
        if (committed != t.committed) set_prefix(t,committed);
        statements_->commit.reset();
        statements_->commit.next();
        t.committed = committed;
    } catch (...) {
        statements_->rollback.reset();
        try { statements_->rollback.next(); } catch (const StoreError&) {}
        throw;
    }
}
void Store::read(const Transfer& t, std::uint64_t offset, std::span<std::uint8_t> bytes) {
    const auto size = t.manifest.wire_size();
    require(offset <= size && bytes.size() <= size-offset,"out-of-bounds read");
    if (ephemeral_) {
        if (!bytes.empty()) {
            require(static_cast<bool>(t.memory_body),"missing staged bytes");
            std::memcpy(bytes.data(),t.memory_body.get()+offset,bytes.size());
        }
        return;
    }
    while (!bytes.empty()) {
        const auto local = offset % block_size;
        const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(block_size-local,bytes.size()));
        Blob blob(db_,body_block(t,offset/block_size),false);
        blob.read(local,bytes.first(n));
        bytes = bytes.subspan(n);
        offset += n;
    }
}
void Store::resize_encoded_body(Transfer& t, std::uint64_t wire) {
    if (ephemeral_) {
        std::unique_ptr<std::uint8_t[],ErasePayload> body(new std::uint8_t[wire],ErasePayload{wire});
        std::memcpy(body.get(),t.memory_body.get(),wire);
        t.memory_body = std::move(body);
    } else {
        const auto last = (wire-1) / block_size;
        Statement trim(db_,"DELETE FROM blocks WHERE transfer=? AND page>?");
        trim.bind(1,t.row);
        trim.bind(2,last);
        trim.next();
        Statement shrink(db_,"UPDATE blocks SET bytes=substr(bytes,1,?) WHERE transfer=? AND page=?");
        shrink.bind(1,wire-last*block_size);
        shrink.bind(2,t.row);
        shrink.bind(3,last);
        shrink.next();
    }
    t.manifest.encoded_size = wire;
}
template<class UseBlock> void Store::read_decoded(const Transfer& t, std::uint64_t first,
                                                 std::uint64_t last, UseBlock&& use) {
    if (first == last) return;
    const auto original = t.manifest.total;
    const auto count = (original + compression_block - 1) / compression_block;
    const auto index_size = compressed_index_size(original);
    const auto body_size = t.manifest.encoded_size - index_size;
    std::array<std::uint32_t,max_compression_blocks+1> offsets{};
    std::array<std::uint8_t,compression_block> packed, plain;
    const auto index = std::span(packed).first(index_size);
    read(t,body_size,index);
    Reader reader{index};
    for (std::uint64_t i = 1; i < count; ++i) offsets[i] = static_cast<std::uint32_t>(reader.number(4));
    offsets[count] = static_cast<std::uint32_t>(body_size);
    for (auto block = first / compression_block; block <= (last-1) / compression_block; ++block) {
        const auto start = block * compression_block;
        const auto width = std::min<std::uint64_t>(compression_block,original-start);
        const auto left = offsets[block], right = offsets[block+1];
        require(right > left && right <= body_size && right-left <= width,"invalid compressed block range");
        const auto input = std::span(packed).first(right-left);
        read(t,left,input);
        View output = input;
        if (input.size() < width) {
            const auto size = pl_lz4_decompress(input.data(),plain.data(),static_cast<int>(input.size()),
                                               static_cast<int>(width));
            require(size == static_cast<int>(width),"invalid compressed block");
            output = View(plain).first(width);
        }
        const auto from = std::max(first,start);
        const auto to = std::min(last,start+width);
        use(output.subspan(from-start,to-from));
    }
}
void Store::read_original(const Transfer& t, std::uint64_t offset, MutableView bytes) {
    if (!t.manifest.encoded_size) {
        read(t,offset,bytes);
        return;
    }
    require(offset <= t.manifest.total && bytes.size() <= t.manifest.total-offset,"out-of-bounds decoded read");
    read_decoded(t,offset,offset+bytes.size(),[&](View block) {
        std::copy(block.begin(),block.end(),bytes.begin());
        bytes = bytes.subspan(block.size());
    });
}
void Store::load_policy(const Id& service, std::set<Fingerprint>& verified,
                        std::set<Fingerprint>& blocked) {
    Statement stmt(db_,"SELECT peer,verified,blocked FROM peer_policy WHERE service=?");
    stmt.bind(1,service);
    while (stmt.next()) {
        Reader reader{stmt.bytes(0)};
        const auto peer = reader.array<32>();
        reader.end();
        if (stmt.integer(1)) {
            require(verified.size() < 256,"verified peer limit in storage");
            verified.insert(peer);
        }
        if (stmt.integer(2)) {
            require(blocked.size() < 256,"blocked peer limit in storage");
            blocked.insert(peer);
        }
    }
}
void Store::persist_policy(const Id& service, const Fingerprint& peer, bool verified, bool blocked) {
    if (!verified && !blocked) {
        Statement remove(db_,"DELETE FROM peer_policy WHERE service=? AND peer=?");
        remove.bind(1,service);
        remove.bind(2,peer);
        remove.next();
        return;
    }
    Statement stmt(db_,"INSERT INTO peer_policy VALUES(?,?,?,?) ON CONFLICT(service,peer) DO UPDATE SET "
                       "verified=excluded.verified,blocked=excluded.blocked "
                       "WHERE verified!=excluded.verified OR blocked!=excluded.blocked");
    stmt.bind(1,service);
    stmt.bind(2,peer);
    stmt.bind(3,verified);
    stmt.bind(4,blocked);
    stmt.next();
}
void Store::restrict_pages(unsigned pages) {
    if (ephemeral_) test_memory_limit_ = std::uint64_t(pages)*4096;
    else execute(("PRAGMA max_page_count=" + std::to_string(pages)).c_str());
}
void Store::save_manifest(const Transfer& t) {
    Statement update(db_,"UPDATE transfers SET manifest=? WHERE rowid=?");
    update.bind(1,encode_manifest(t.manifest));
    update.bind(2,t.row);
    update.next();
}
pl_result Store::stage_snapshot(Transfer& t, pl_stream_read_fn source, void* context, bool try_compression) {
    const auto total = t.manifest.total;
    const auto count = (total + compression_block - 1) / compression_block;
    std::array<std::uint32_t,max_compression_blocks+1> offsets{};
    std::array<std::uint8_t,compression_block> raw, packed;
    StreamingDigest digest;
    for (std::uint64_t block = 0; block < count; ++block) {
        const auto start = block * compression_block;
        const auto width = static_cast<std::uint32_t>(std::min<std::uint64_t>(compression_block,total-start));
        for (std::uint32_t filled = 0; filled < width;) {
            std::uint32_t read{};
            const auto result = source(context,raw.data()+filled,width-filled,&read);
            if (result != PL_OK) return result;
            if (read > width-filled) return PL_INVALID;
            if (read == 0) return PL_IO;
            filled += read;
        }
        const auto bytes = View(raw).first(width);
        digest.update(bytes);
        const auto encoded = try_compression
            ? pl_lz4_compress(raw.data(),packed.data(),static_cast<int>(width),static_cast<int>(width)-1) : 0;
        const auto body = encoded > 0 ? View(packed).first(static_cast<std::size_t>(encoded)) : bytes;
        write_body(t,offsets[block],body);
        offsets[block+1] = offsets[block] + static_cast<std::uint32_t>(body.size());
    }
    std::uint32_t extra{};
    const auto result = source(context,raw.data(),1,&extra);
    if (result != PL_OK) return result;
    if (extra > 1) return PL_INVALID;
    if (extra) return PL_IO;
    t.manifest.digest = digest.finish();

    const auto body_size = offsets[count];
    if (body_size == total) return PL_OK;
    const auto index_size = compressed_index_size(total);
    if (body_size + index_size + compression_offer_overhead < total) {
        const auto index = std::span(packed).first(index_size);
        PacketWriter writer(index);
        for (std::uint64_t block = 1; block < count; ++block) writer.put(offsets[block],4);
        write_body(t,body_size,index);
        resize_encoded_body(t,body_size+index_size);
        return PL_OK;
    }

    // Each block's raw offset is at or after its staged offset. Expanding
    // backwards preserves the earlier blocks, even when a block is shifted.
    for (auto remaining = count; remaining > 0; --remaining) {
        const auto block = remaining-1;
        const auto start = block * compression_block;
        const auto width = std::min<std::uint64_t>(compression_block,total-start);
        const auto size = offsets[block+1]-offsets[block];
        if (size == width && offsets[block] == start) break;
        const auto bytes = std::span(packed).first(size);
        read(t,offsets[block],bytes);
        if (size == width) {
            write_body(t,start,bytes);
        } else {
            const auto decoded = pl_lz4_decompress(bytes.data(),raw.data(),static_cast<int>(size),
                                                  static_cast<int>(width));
            require(decoded == static_cast<int>(width),"invalid staged compressed block");
            write_body(t,start,View(raw).first(width));
        }
    }
    return PL_OK;
}
pl_result Store::snapshot(const TransferKey& key, Transfer& t, pl_stream_read_fn source, void* context,
                          bool try_compression) {
    if (ephemeral_) {
        reserve_memory(t,{});
        const auto result = stage_snapshot(t,source,context,try_compression);
        t.retained = result == PL_OK;
        return result;
    }
    execute("BEGIN IMMEDIATE");
    try {
        insert_row(key,t,true,{});
        const auto result = stage_snapshot(t,source,context,try_compression);
        if (result != PL_OK) {
            execute("ROLLBACK");
            return result;
        }
        save_manifest(t);
        execute("COMMIT");
        return PL_OK;
    } catch (...) {
        sqlite3_exec(db_,"ROLLBACK",nullptr,nullptr,nullptr);
        throw;
    }
}
Fingerprint Store::digest(const Transfer& t, Utf8Validator* text) {
    if (ephemeral_ && !t.manifest.encoded_size) {
        require(!t.manifest.total || static_cast<bool>(t.memory_body),"missing staged bytes");
        const View bytes(t.memory_body.get(),static_cast<std::size_t>(t.manifest.total));
        if (text) text->feed(bytes);
        return sha256(bytes);
    }
    StreamingDigest digest;
    const auto update = [&](View bytes) {
        if (text) text->feed(bytes);
        digest.update(bytes);
    };
    if (t.manifest.encoded_size) {
        read_decoded(t,0,t.manifest.total,update);
    } else if (t.manifest.total) {
        std::array<std::uint8_t,16384> buffer{};
        for (std::uint64_t offset = 0; offset < t.manifest.total;) {
            const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(),t.manifest.total-offset));
            const auto bytes = std::span(buffer).first(count);
            read(t,offset,bytes);
            update(bytes);
            offset += count;
        }
    }
    return digest.finish();
}
}
