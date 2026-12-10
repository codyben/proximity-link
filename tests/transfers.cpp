#include "../examples/common/sim_pair.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <span>
#include <string_view>
#include <vector>
#if defined(__unix__)
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {
using sample::check;
namespace fs = std::filesystem;
#define CHECK(x) do { if (!(x)) throw std::runtime_error("Line " + std::to_string(__LINE__) + ": " #x); } while (false)
const pl_uuid files{{0x35,0xfa,0x29,0x10,0x99,0xc6,0x45,0x40,0x9e,0x0e,0x3f,0x35,0x77,0x7d,0xdf,0xda}};
const pl_uuid unrelated{{0x42}};
const pl_object_config file{sizeof(file),PL_ABI_VERSION,PL_KIND_FILE,"application/octet-stream","artifact.bin",nullptr,0};

struct Endpoints {
    sample::Node sender, receiver;
    pl_service *a, *b, *other;
    pl_peer_info to, from;
    Endpoints(sample::Simulator& sim, const char* sdir = nullptr, const char* rdir = nullptr, bool start = true)
        : sender(sim,sdir,sdir ? sent_seed.data() : nullptr), receiver(sim,rdir,rdir ? recv_seed.data() : nullptr),
          a(sender.service(files)), b(receiver.service(files)), other(receiver.service(unrelated)) {
        check(pl_sim_set_roles(sender.handle,PL_SIM_CENTRAL));
        check(pl_sim_set_roles(receiver.handle,PL_SIM_PERIPHERAL));
        if (start) connect(sim);
    }
    void connect(sample::Simulator& sim) {
        sender.start();
        receiver.start();
        sim.advance(1000);
        to = sample::peer(a);
        from = sample::peer(b);
    }
    static constexpr std::array<uint8_t,64> sent_seed{19,3,17};
    static constexpr std::array<uint8_t,64> recv_seed{33,9,73,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,27};
    pl_uuid offer(sample::Simulator& sim, const std::vector<uint8_t>& bytes, uint32_t flags = 0) {
        to = sample::peer(a);
        from = sample::peer(b);
        pl_uuid id{};
        check(pl_send_object_ex(a,to.handle,&file,bytes.data(),bytes.size(),flags,&id));
        sim.advance(1000);
        CHECK(sample::status(b,from.fingerprint,id,PL_INBOUND).state == PL_WAITING_CONSENT);
        return id;
    }
    void accept(const pl_uuid& id) {
        check(pl_accept_object(b,&from.fingerprint,&id,1));
    }
    void verify(const pl_uuid& id, const std::vector<uint8_t>& bytes) {
        const auto outbound = sample::status(a,to.fingerprint,id,PL_OUTBOUND);
        const auto inbound = sample::status(b,from.fingerprint,id,PL_INBOUND);
        CHECK(outbound.state == PL_VERIFIED && inbound.state == PL_VERIFIED);
        CHECK(outbound.bytes == bytes.size() && inbound.bytes == bytes.size());
        CHECK(std::equal(std::begin(outbound.sha256),std::end(outbound.sha256),std::begin(inbound.sha256)));
        std::vector<uint8_t> actual(bytes.size());
        for (std::size_t offset = 0; offset < bytes.size() || (!offset && bytes.empty());) {
            auto capacity = static_cast<uint32_t>(std::min<std::size_t>(32768,bytes.size()-offset));
            uint32_t read{};
            auto* buffer = bytes.empty() ? nullptr : actual.data()+offset;
            check(pl_read_received(b,&from.fingerprint,&id,offset,buffer,capacity,&read));
            CHECK(read == capacity);
            if (!read) break;
            offset += read;
        }
        CHECK(actual == bytes);
    }
};
void advance_to_completion(sample::Simulator& sim, Endpoints& peer, const pl_uuid& id) {
    for (unsigned i = 0; i < 500; ++i) {
        sim.advance(1000);
        if (sample::status(peer.a,peer.to.fingerprint,id,PL_OUTBOUND).state == PL_VERIFIED) return;
    }
    throw std::runtime_error("Transfer did not complete");
}
std::vector<uint8_t> pattern(std::size_t size) {
    std::vector<uint8_t> result(size);
    std::mt19937 rng(20261127);
    for (std::size_t i = 0; i < size; ++i)
        result[i] = static_cast<uint8_t>(i < 256 ? i : rng());
    return result;
}
std::vector<uint8_t> compressible(std::size_t size) {
    auto bytes = pattern(size);
    std::fill(bytes.begin()+std::min<std::size_t>(size,65536),bytes.end(),0x6b);
    return bytes;
}
void compression_and_fallback() {
    sample::Simulator sim;
    Endpoints peer(sim);
    const auto transfer = [&](const std::vector<uint8_t>& bytes, uint32_t flags) {
        pl_sim_stats before{sizeof(before),PL_ABI_VERSION};
        check(pl_sim_get_stats(sim.handle,&before));
        const auto id = peer.offer(sim,bytes,flags);
        const auto inbound = sample::status(peer.b,peer.from.fingerprint,id,PL_INBOUND);
        CHECK(inbound.total == bytes.size() && inbound.bytes == 0);
        uint32_t count{};
        CHECK(pl_read_received(peer.b,&peer.from.fingerprint,&id,0,nullptr,0,&count) == PL_POLICY);
        peer.accept(id);
        advance_to_completion(sim,peer,id);
        peer.verify(id,bytes);
        if (bytes.size() > 65536 + 64) {
            std::array<uint8_t,128> cross{};
            check(pl_read_received(peer.b,&peer.from.fingerprint,&id,65500,cross.data(),cross.size(),&count));
            CHECK(count == cross.size() && std::equal(cross.begin(),cross.end(),bytes.begin()+65500));
        }
        check(pl_discard_received(peer.b,&peer.from.fingerprint,&id));
        pl_sim_stats after{sizeof(after),PL_ABI_VERSION};
        check(pl_sim_get_stats(sim.handle,&after));
        return after.wire_bytes-before.wire_bytes;
    };
    const auto mixed = compressible(3*65536+137);
    const auto raw_size = transfer(mixed,0);
    CHECK(transfer(mixed,PL_COMPRESS_IF_SMALLER) < raw_size / 2);
    const auto random = pattern(8192);
    const auto random_size = transfer(random,0);
    CHECK(transfer(random,PL_COMPRESS_IF_SMALLER) == random_size);
    const auto marginal = compressible(65536+16);
    const auto marginal_size = transfer(marginal,0);
    CHECK(transfer(marginal,PL_COMPRESS_IF_SMALLER) == marginal_size);
    const auto empty_size = transfer({},0);
    CHECK(transfer({},PL_COMPRESS_IF_SMALLER) == empty_size);
}
void malformed_compression(uint8_t second_block_offset) {
    sample::Simulator sim;
    Endpoints peer(sim);
    const pl_uuid id{{0x71}};
    const auto send = [&](uint32_t opcode,const std::vector<uint8_t>& body) {
        check(pl_sim_send_record(peer.a,peer.to.handle,opcode,2,body.data(),body.size()));
        sim.advance();
    };
    std::vector<uint8_t> manifest{0xa9,1,0x50};
    manifest.insert(manifest.end(),std::begin(id.bytes),std::end(id.bytes));
    const std::vector<uint8_t> prefix{2,2,3,0x1a,0,1,0,1,4,0x58,32}; // 65,537 original bytes.
    manifest.insert(manifest.end(),prefix.begin(),prefix.end());
    manifest.resize(manifest.size()+32,0);
    const std::vector<uint8_t> metadata{5,0x61,'x',8,0x19,2,0,9,0x50};
    manifest.insert(manifest.end(),metadata.begin(),metadata.end());
    manifest.insert(manifest.end(),std::begin(files.bytes),std::end(files.bytes));
    manifest.insert(manifest.end(),{12,1,13,8});
    send(0x20,manifest);
    peer.accept(id);
    std::vector<uint8_t> data(std::begin(id.bytes),std::end(id.bytes));
    data.resize(26+8,0);
    data[24] = 8;
    data[30] = second_block_offset; // Test an invalid offset and an invalid compressed block.
    send(0x23,data);
    send(0x26,{std::begin(id.bytes),std::end(id.bytes)});
    const auto outcome = sample::status(peer.b,peer.from.fingerprint,id,PL_INBOUND);
    CHECK(outcome.state == PL_FAILED && outcome.result == PL_INTEGRITY);
    uint32_t count{};
    CHECK(pl_read_received(peer.b,&peer.from.fingerprint,&id,0,nullptr,0,&count) == PL_POLICY);
}
void basic() {
    sample::Simulator sim;
    Endpoints peer(sim);
    for (const auto size : {0u,1u,1024u,1024u*1024u,2u*1024u*1024u}) {
        const auto bytes = pattern(size);
        const auto id = peer.offer(sim,bytes);
        uint32_t count{};
        CHECK(pl_read_received(peer.b,&peer.from.fingerprint,&id,0,nullptr,0,&count) == PL_POLICY);
        CHECK(pl_accept_object(peer.other,&peer.from.fingerprint,&id,1) == PL_NOT_FOUND);
        CHECK(pl_pause_transfer(peer.other,&peer.to.fingerprint,&id) == PL_NOT_FOUND);
        peer.accept(id);
        advance_to_completion(sim,peer,id);
        peer.verify(id,bytes);
        check(pl_discard_received(peer.b,&peer.from.fingerprint,&id));
        CHECK(pl_read_received(peer.b,&peer.from.fingerprint,&id,0,nullptr,0,&count) == PL_NOT_FOUND);
    }
    auto id = peer.offer(sim,pattern(2048));
    check(pl_accept_object(peer.b,&peer.from.fingerprint,&id,0));
    sim.advance();
    CHECK(sample::status(peer.a,peer.to.fingerprint,id,PL_OUTBOUND).result == PL_POLICY);
    id = peer.offer(sim,pattern(262144));
    peer.accept(id);
    check(pl_pause_transfer(peer.a,&peer.to.fingerprint,&id));
    sim.advance();
    CHECK(sample::status(peer.a,peer.to.fingerprint,id,PL_OUTBOUND).state == PL_PAUSED);
    CHECK(sample::status(peer.b,peer.from.fingerprint,id,PL_INBOUND).bytes == 0);
    check(pl_resume_transfer(peer.a,&peer.to.fingerprint,&id));
    check(pl_sim_inject(sim.handle,peer.sender.handle,peer.receiver.handle,PL_SIM_DISCONNECT,3000));
    sim.advance();
    CHECK(sample::status(peer.b,peer.from.fingerprint,id,PL_INBOUND).bytes > 0);
    check(pl_cancel_transfer(peer.a,&peer.to.fingerprint,&id));
    for (unsigned i = 0; i < 3; ++i) sim.advance(1000);
    CHECK(sample::status(peer.b,peer.from.fingerprint,id,PL_INBOUND).state == PL_TRANSFER_CANCELLED);
}
void storage_full(const char* receiver_dir = nullptr) {
    sample::Simulator sim;
    Endpoints peer(sim,nullptr,receiver_dir);
    const auto id = peer.offer(sim,pattern(128 * 1024));
    check(pl_sim_set_storage_limit(peer.receiver.handle,1));
    CHECK(pl_accept_object(peer.b,&peer.from.fingerprint,&id,1) == PL_QUOTA);
    sim.advance();
    CHECK(sample::status(peer.a,peer.to.fingerprint,id,PL_OUTBOUND).result == PL_QUOTA);
}
void duplicate_data() {
    sample::Simulator sim;
    Endpoints peer(sim);
    const auto id = peer.offer(sim,pattern(1024));
    check(pl_pause_transfer(peer.a,&peer.to.fingerprint,&id));
    peer.accept(id);
    sim.advance();
    std::vector<uint8_t> data(std::begin(id.bytes),std::end(id.bytes));
    data.resize(26+512,0x66);
    std::fill(data.begin()+16,data.begin()+26,0);
    data[17] = 2; // Offset 512. A noncontiguous range must not advance the prefix.
    data[25] = 2; // Chunk size 512.
    auto transmit = [&] {
        check(pl_sim_send_record(peer.a,peer.to.handle,0x23,2,data.data(),data.size()));
        sim.advance();
    };
    transmit();
    transmit();
    CHECK(sample::status(peer.b,peer.from.fingerprint,id,PL_INBOUND).bytes == 0);
    data[17] = 0;
    transmit();
    CHECK(sample::status(peer.b,peer.from.fingerprint,id,PL_INBOUND).bytes == 1024);
    transmit();
    data.back() ^= 1;
    transmit();
    const auto failure = sample::status(peer.b,peer.from.fingerprint,id,PL_INBOUND);
    CHECK(failure.state == PL_FAILED && failure.result == PL_INTEGRITY);
}
void lost_complete() {
    sample::Simulator sim;
    Endpoints peer(sim);
    const std::vector<uint8_t> bytes{0xcf};
    const auto id = peer.offer(sim,bytes);
    peer.accept(id);
    // ACCEPT and the initial/final ACKs are delivered. Drop the first byte of COMPLETE.
    constexpr unsigned record_overhead = 2+4+22; // v2 outer prefix, opcode header, TLS 1.3.
    check(pl_sim_inject(sim.handle,peer.receiver.handle,peer.sender.handle,PL_SIM_DISCONNECT,
        (22+record_overhead)+2*(29+record_overhead)));
    sim.advance();
    CHECK(sample::status(peer.b,peer.from.fingerprint,id,PL_INBOUND).state == PL_VERIFIED);
    CHECK(sample::status(peer.a,peer.to.fingerprint,id,PL_OUTBOUND).state != PL_VERIFIED);
    advance_to_completion(sim,peer,id);
    peer.verify(id,bytes);
    uint32_t count{};
    check(pl_list_transfers(peer.b,nullptr,0,&count));
    CHECK(count == 1);
}
struct Temp {
    fs::path dir;
    Temp() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = fs::temp_directory_path() / ("pl-simulation-" + std::to_string(stamp));
        fs::create_directory(dir);
        fs::permissions(dir,fs::perms::owner_all,fs::perm_options::replace);
        fs::create_directory(dir/"a");
        fs::create_directory(dir/"b");
    }
    ~Temp() { std::error_code ec; fs::remove_all(dir,ec); }
};
struct SequentialSource {
    std::span<const uint8_t> bytes;
    std::size_t position{};
    unsigned calls{}, eof{};
    std::size_t fail_after{std::string_view::npos};

    static pl_result read(void* context, uint8_t* buffer, uint32_t capacity, uint32_t* count) {
        auto& source = *static_cast<SequentialSource*>(context);
        CHECK(capacity > 0 && capacity <= 65536);
        CHECK(source.eof == 0);
        ++source.calls;
        if (source.position >= source.fail_after) return PL_CANCELLED;
        const auto size = std::min<std::size_t>({capacity,3073,source.bytes.size()-source.position});
        std::ranges::copy(source.bytes.subspan(source.position,size),buffer);
        source.position += size;
        *count = static_cast<uint32_t>(size);
        if (!size) ++source.eof;
        return PL_OK;
    }
};
void streaming_source() {
    Temp temp;
    const auto sender = (temp.dir/"a").string();
    sample::Simulator sim;
    const auto bytes = compressible(3*65536+137);
    {
        Endpoints peer(sim,sender.c_str());
        const auto send = [&](SequentialSource& source, uint64_t size, uint32_t flags, pl_uuid& id) {
            return pl_send_stream(peer.a,peer.to.handle,&file,size,SequentialSource::read,&source,flags,&id);
        };
        pl_uuid rejected{{0xad}};
        SequentialSource abort{bytes};
        abort.fail_after = 65536;
        CHECK(send(abort,bytes.size(),PL_COMPRESS_IF_SMALLER,rejected) == PL_CANCELLED);
        CHECK(abort.position == 65536 && rejected.bytes[0] == 0xad);
        SequentialSource short_source{std::span(bytes).first(65537)};
        CHECK(send(short_source,bytes.size(),PL_COMPRESS_IF_SMALLER,rejected) == PL_IO);
        CHECK(short_source.eof == 1);
        SequentialSource long_source{bytes};
        CHECK(send(long_source,bytes.size()-1,PL_COMPRESS_IF_SMALLER,rejected) == PL_IO);
        CHECK(long_source.position == bytes.size() && long_source.eof == 0);
        const auto bad_count = [](void*, uint8_t*, uint32_t capacity, uint32_t* count) -> pl_result {
            *count = capacity+1;
            return PL_OK;
        };
        CHECK(pl_send_stream(peer.a,peer.to.handle,&file,1,bad_count,nullptr,0,&rejected) == PL_INVALID);
        sim.advance();
        uint32_t count{};
        check(pl_list_transfers(peer.a,nullptr,0,&count));
        CHECK(count == 0);
        check(pl_list_transfers(peer.b,nullptr,0,&count));
        CHECK(count == 0);
    }
    Endpoints peer(sim,sender.c_str());
    uint32_t count{};
    check(pl_list_transfers(peer.a,nullptr,0,&count));
    CHECK(count == 0);
    const auto transfer = [&](std::span<const uint8_t> payload, uint32_t flags) {
        pl_sim_stats before{sizeof(before),PL_ABI_VERSION}, after{sizeof(after),PL_ABI_VERSION};
        check(pl_sim_get_stats(sim.handle,&before));
        pl_uuid id{};
        {
            SequentialSource source{payload};
            check(pl_send_stream(peer.a,peer.to.handle,&file,payload.size(),
                                 SequentialSource::read,&source,flags,&id));
            CHECK(source.position == payload.size() && source.eof == 1);
            if (!payload.empty()) CHECK(source.calls > payload.size()/3073);
        }
        sim.advance();
        peer.accept(id);
        advance_to_completion(sim,peer,id);
        peer.verify(id,{payload.begin(),payload.end()});
        check(pl_discard_received(peer.b,&peer.from.fingerprint,&id));
        check(pl_sim_get_stats(sim.handle,&after));
        return after.wire_bytes-before.wire_bytes;
    };
    const auto raw = transfer(bytes,0);
    CHECK(transfer(bytes,PL_COMPRESS_IF_SMALLER) < raw/2);
    const auto empty = transfer({},0);
    CHECK(transfer({},PL_COMPRESS_IF_SMALLER) == empty);
}
void storage_backends() {
    Temp temp;
    const auto receiver = (temp.dir/"b").string();
    storage_full(receiver.c_str());

    sample::Simulator sim;
    Endpoints peer(sim);
    const auto source = (temp.dir/"source.bin").string();
    const auto bytes = pattern(4097);
    {
        std::ofstream output(source,std::ios::binary);
        CHECK(output.write(reinterpret_cast<const char*>(bytes.data()),
                           static_cast<std::streamsize>(bytes.size())).good());
    }
    pl_uuid id{};
    check(pl_send_file(peer.a,peer.to.handle,&file,source.c_str(),&id));
    CHECK(fs::remove(source));
    sim.advance();
    peer.accept(id);
    advance_to_completion(sim,peer,id);
    peer.verify(id,bytes);
}
void suspend_on_disk(const Temp& temp, const std::vector<uint8_t>& bytes, uint32_t flags) {
    sample::Simulator sim;
    const auto a = (temp.dir/"a").string(), b = (temp.dir/"b").string(), filename = (temp.dir/"source.bin").string();
    Endpoints peer(sim,a.c_str(),b.c_str());
    {
        std::ofstream output(filename,std::ios::binary);
        output.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
        CHECK(output.good());
    }
    check(pl_verify_peer(peer.a,peer.to.handle,&peer.to.fingerprint));
    pl_runtime* competing{};
    const pl_config locked{sizeof(locked),PL_ABI_VERSION,sim.handle,a.c_str(),Endpoints::sent_seed.data()};
    CHECK(pl_create(&locked,&competing) == PL_IO && !competing);
    pl_uuid id{};
    check(pl_send_file_ex(peer.a,peer.to.handle,&file,filename.c_str(),flags,&id));
    fs::remove(filename);
    sim.advance();
    peer.accept(id);
    check(pl_sim_inject(sim.handle,peer.sender.handle,peer.receiver.handle,PL_SIM_DISCONNECT,
                        flags ? 6500 : 200123));
    sim.advance();
    const auto received = sample::status(peer.b,peer.from.fingerprint,id,PL_INBOUND);
    CHECK(received.bytes > 0 && received.bytes < bytes.size());
#if defined(__unix__)
    _exit(0);
#endif
}
void restart(unsigned size, uint32_t flags = 0) {
    Temp temp;
    const auto bytes = flags ? compressible(size) : pattern(size);
#if defined(__unix__)
    const auto pid = fork();
    CHECK(pid != -1);
    if (pid == 0) {
        try { suspend_on_disk(temp,bytes,flags); }
        catch (const std::exception& e) { std::cerr << e.what() << '\n'; _exit(1); }
        _exit(2);
    }
    int status{};
    CHECK(waitpid(pid,&status,0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
#else
    suspend_on_disk(temp,bytes,flags);
#endif
    sample::Simulator sim(20,20);
    const auto a = (temp.dir/"a").string(), b = (temp.dir/"b").string();
    pl_transfer_info row{};
    {
        Endpoints peer(sim,a.c_str(),b.c_str(),false);
        uint32_t count{};
        check(pl_list_transfers(peer.b,&row,1,&count));
        CHECK(count == 1 && row.inbound && row.bytes > 0 && row.bytes < size);
        const auto previous = row.bytes;
        peer.connect(sim);
        CHECK(peer.to.verified);
        advance_to_completion(sim,peer,row.id);
        peer.verify(row.id,bytes);
        pl_sim_stats stats{sizeof(stats),PL_ABI_VERSION};
        check(pl_sim_get_stats(sim.handle,&stats));
        if (flags) CHECK(stats.wire_bytes < (size-previous)*0.3);
        else CHECK(previous > 100000 && stats.wire_bytes < (size-previous)*1.4);
    }
    if (flags) {
        sample::Node reopened(sim,b.c_str(),Endpoints::recv_seed.data());
        auto* receiver = reopened.service(files);
        CHECK(sample::status(receiver,row.peer,row.id,PL_INBOUND).state == PL_VERIFIED);
        std::array<uint8_t,128> tail{};
        uint32_t count{};
        check(pl_read_received(receiver,&row.peer,&row.id,size-tail.size(),tail.data(),tail.size(),&count));
        CHECK(count == tail.size() && std::equal(tail.begin(),tail.end(),bytes.end()-tail.size()));
    }
}
void schema_policy() {
    sample::Simulator sim;
    sample::Node a(sim), b(sim);
    const pl_schema inventory{"inventory.snapshot",1}, incompatible{"inventory.snapshot",2};
    auto* left = a.service(files,0,&inventory,2048);
    auto* right = b.service(files,0,&incompatible);
    a.start(); b.start(); sim.advance();
    auto to = sample::peer(left);
    const auto bytes = pattern(1024);
    const pl_object_config typed{sizeof(typed),PL_ABI_VERSION,PL_KIND_APPLICATION,"application/cbor",nullptr,
                                 inventory.id,inventory.version};
    pl_uuid id{};
    const auto oversized = pattern(2049);
    CHECK(pl_send_object(left,to.handle,&typed,oversized.data(),oversized.size(),&id) == PL_QUOTA);
    check(pl_send_object(left,to.handle,&typed,bytes.data(),bytes.size(),&id));
    sim.advance();
    CHECK(sample::status(left,to.fingerprint,id,PL_OUTBOUND).result == PL_POLICY);
    uint32_t count{};
    check(pl_list_transfers(right,nullptr,0,&count));
    CHECK(count == 0);
}
}

int main(int argc, char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "max-compressed") {
        restart(64 * 1024 * 1024,PL_COMPRESS_IF_SMALLER);
    } else if (argc > 1) {
        restart(64 * 1024 * 1024);
    } else {
        basic();
        storage_full();
        storage_backends();
        duplicate_data();
        lost_complete();
        restart(1024 * 1024);
        compression_and_fallback();
        streaming_source();
        malformed_compression(0);
        malformed_compression(2);
        restart(1024 * 1024,PL_COMPRESS_IF_SMALLER);
        schema_policy();
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
