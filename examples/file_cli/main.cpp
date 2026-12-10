#include "../common/sim_pair.hpp"
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string_view>

int main(int argc, char** argv) try {
    if (argc != 4 || std::string_view(argv[1]) != "--accept") {
        std::cerr << "Usage: pl_file --accept INPUT OUTPUT\n"
                     "Both endpoints run in the local simulator. OUTPUT must be new.\n";
        return 2;
    }
    sample::Simulator sim;
    sample::Node sender(sim), receiver(sim);
    const pl_uuid service{{0x35,0xfa,0x29,0x10,0x99,0xc6,0x45,0x40,0x9e,0x0e,0x3f,0x35,0x77,0x7d,0xdf,0xda}};
    auto* a = sender.service(service);
    auto* b = receiver.service(service);
    sender.start();
    receiver.start();
    sim.advance();
    const auto to = sample::peer(a), from = sample::peer(b);
    const pl_object_config cfg{sizeof(cfg),PL_ABI_VERSION,PL_KIND_FILE,nullptr,nullptr,nullptr,0};
    pl_uuid id{};
    sample::check(pl_send_file(a,to.handle,&cfg,argv[2],&id));
    sim.advance();
    sample::check(pl_accept_object(b,&from.fingerprint,&id,1));
    pl_transfer_info transfer{};
    for (unsigned attempts = 0; attempts < 500; ++attempts) {
        sim.advance();
        transfer = sample::status(a,to.fingerprint,id,PL_OUTBOUND);
        if (transfer.state == PL_VERIFIED || transfer.state == PL_FAILED) break;
    }
    if (transfer.state != PL_VERIFIED) throw std::runtime_error("Remote verification failed");
    const auto path = std::filesystem::path(reinterpret_cast<const char8_t*>(argv[3]));
#ifdef _WIN32
    auto* raw = _wfopen(path.c_str(),L"wbx");
#else
    auto* raw = std::fopen(path.c_str(),"wbx");
#endif
    if (!raw) throw std::runtime_error("Cannot create new output file");
    const auto close = [](std::FILE* file) { std::fclose(file); };
    std::unique_ptr<std::FILE,decltype(close)> output(raw,close);
    try {
        std::array<uint8_t,32768> buffer{};
        for (uint64_t offset = 0; offset < transfer.total;) {
            uint32_t count{};
            sample::check(pl_read_received(b,&from.fingerprint,&id,offset,buffer.data(),
                                           static_cast<uint32_t>(buffer.size()),&count));
            if (!count || std::fwrite(buffer.data(),1,count,output.get()) != count)
                throw std::runtime_error("Output write failed");
            offset += count;
        }
        if (std::fclose(output.release()) != 0) throw std::runtime_error("Output close failed");
    } catch (...) {
        output.reset();
        std::error_code ignored;
        std::filesystem::remove(path,ignored);
        throw;
    }
    std::cout << "Exported " << transfer.total << " verified bytes\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
