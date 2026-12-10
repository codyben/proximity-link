#include "../examples/common/sim_pair.hpp"
#include "allocations.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <string_view>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;
const pl_uuid service{{0xb4,0x29,0x6a,0x08,0xb4,0x52,0x49,0x05,0x8b,0x39,0x40,0x3c,0xb5,0xf8,0x0c,0xec}};
const pl_object_config object{sizeof(object),PL_ABI_VERSION,PL_KIND_FILE,
                              "application/octet-stream","benchmark.bin",nullptr,0};
const std::array<uint8_t,64> a_seed{1}, b_seed{2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
                                       0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,8};

struct Storage {
    fs::path root;
    std::string first, second;

    explicit Storage(bool persistent) {
        if (!persistent) return;
        root = fs::temp_directory_path() / ("pl-transfer-bench-" +
            std::to_string(Clock::now().time_since_epoch().count()));
        fs::create_directory(root);
        fs::permissions(root,fs::perms::owner_all,fs::perm_options::replace);
        fs::create_directory(root/"a");
        fs::create_directory(root/"b");
        first = (root/"a").string();
        second = (root/"b").string();
    }
    ~Storage() {
        if (!root.empty()) {
            std::error_code error;
            fs::remove_all(root,error);
        }
    }
};

double run(const std::vector<uint8_t>& bytes, bool persist, uint32_t flags, std::size_t& allocations) {
    Storage storage(persist);
    sample::Simulator sim(20,20);
    sample::Node sender(sim,persist ? storage.first.c_str() : nullptr,a_seed.data());
    sample::Node receiver(sim,persist ? storage.second.c_str() : nullptr,b_seed.data());
    auto* a = sender.service(service);
    auto* b = receiver.service(service);
    sender.start();
    receiver.start();
    sim.advance();
    const auto to = sample::peer(a), from = sample::peer(b);
    pl_uuid id{};

    const auto begin = Clock::now();
    sample::check(pl_send_object_ex(a,to.handle,&object,bytes.data(),bytes.size(),flags,&id));
    sim.advance();
    const auto offer = sample::status(b,from.fingerprint,id,PL_INBOUND);
    if (offer.state != PL_WAITING_CONSENT) throw std::runtime_error("Expected explicit file consent");
    sample::check(pl_accept_object(b,&from.fingerprint,&id,1));
    benchmark::AllocationCount count_allocations(allocations);
    auto complete = false;
    for (unsigned poll = 0; poll < 512; ++poll) {
        sim.advance();
        const auto state = sample::status(a,to.fingerprint,id,PL_OUTBOUND).state;
        if (state == PL_VERIFIED) { complete = true; break; }
        if (state == PL_FAILED) throw std::runtime_error("Transfer failed");
    }
    if (!complete) throw std::runtime_error("Transfer did not drain");
    std::array<uint8_t,32768> received{};
    for (std::size_t at = 0; at < bytes.size();) {
        uint32_t count{};
        sample::check(pl_read_received(b,&from.fingerprint,&id,at,received.data(),received.size(),&count));
        const auto expected = std::min(received.size(),bytes.size()-at);
        if (count != expected || !std::equal(received.begin(),received.begin()+count,bytes.begin()+at))
            throw std::runtime_error("Received data differs");
        at += count;
    }
    count_allocations.stop();
    return std::chrono::duration<double>(Clock::now()-begin).count();
}
}

int main(int argc, char** argv) try {
    const std::string medium = argc > 1 ? argv[1] : "memory";
    const auto mib = argc > 2 ? std::stoul(argv[2]) : 8;
    const auto repeats = argc > 3 ? std::stoul(argv[3]) : 5;
    const char* usage = "Usage: transfer_benchmark [memory|disk] [MiB 1..64] [runs 1..50] "
                        "[--compress] [--require-no-cxx-allocations]";
    bool require_zero = false;
    uint32_t flags = 0;
    for (int i = 4; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--compress" && !flags) flags = PL_COMPRESS_IF_SMALLER;
        else if (arg == "--require-no-cxx-allocations" && !require_zero) require_zero = true;
        else throw std::runtime_error(usage);
    }
    if ((medium != "memory" && medium != "disk") || mib < 1 || mib > 64 || repeats < 1 || repeats > 50)
        throw std::runtime_error(usage);
    std::vector<uint8_t> bytes(mib*1024*1024);
    for (std::size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<uint8_t>(i ^ (i >> 8));
    std::vector<double> times;
    bool all_zero = true;
    for (unsigned i = 0; i < repeats; ++i) {
        std::size_t allocations = 0;
        const auto elapsed = run(bytes,medium == "disk",flags,allocations);
        all_zero &= allocations == 0;
        std::cout << std::fixed << std::setprecision(3) << "run " << i+1 << ": " << elapsed << " s"
                  << ", " << allocations << " C++ allocations after consent\n";
        times.push_back(elapsed);
    }
    std::ranges::sort(times);
    const auto middle = times.size()/2;
    const auto median = times.size()%2 ? times[middle] : (times[middle-1]+times[middle])/2;
    std::cout << medium << ' ' << mib << " MiB median " << median << " s ("
              << mib/median << " MiB/s)\n";
    return require_zero && !all_zero ? 1 : 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
