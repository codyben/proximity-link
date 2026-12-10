#include "simulator.hpp"

pl_result pl_get_peer_security(pl_service* service,pl_peer peer,pl_security_info* output) {
    if (!service || !output || output->size < sizeof(*output) || output->abi_version != PL_ABI_VERSION)
        return PL_INVALID;
    pl::Connection* link{}; unsigned side{};
    if (!pl::has_remote(*service,peer,link,side)) return PL_DISCONNECTED;
    *output = {};
    output->size=sizeof(*output); output->abi_version=PL_ABI_VERSION;
    output->wire_major=2; output->key_agreement=PL_KEX_X25519_MLKEM768;
    output->authentication=PL_AUTH_MLDSA65; output->cipher=PL_CIPHER_AES256_GCM;
    output->fingerprint=pl::to_c<pl_fingerprint>(pl::remote_fingerprint(*link,side));
    output->verified=service->verified.contains(pl::remote_fingerprint(*link,side));
    return PL_OK;
}

uint32_t pl_abi_version(void) { return PL_ABI_VERSION; }
pl_result pl_identity_fingerprint(const pl_runtime* runtime, pl_fingerprint* output) {
    if (!runtime || !output) return PL_INVALID;
    *output = pl::to_c<pl_fingerprint>(runtime->identity->fingerprint);
    return PL_OK;
}

pl_result pl_create(const pl_config* config, pl_runtime** output) {
    if (!output) return PL_INVALID;
    *output = nullptr;
    if (!config || config->size < sizeof(*config) || config->abi_version != PL_ABI_VERSION)
        return PL_INVALID;
    return pl::boundary([&] {
        auto runtime = std::make_unique<pl_runtime>();
        runtime->simulator = config->simulator;
        if (config->storage_directory) {
            if (!config->identity_seed || !*config->storage_directory) return PL_INVALID;
            runtime->storage = std::filesystem::path(reinterpret_cast<const char8_t*>(config->storage_directory));
            if (!std::filesystem::is_directory(runtime->storage)) return PL_INVALID;
        }
        runtime->identity = std::make_unique<pl::Identity>(config->identity_seed);
        const auto db = runtime->storage.empty() ? std::filesystem::path{} : runtime->storage / "proximitylink.sqlite3";
        runtime->store = std::make_unique<pl::Store>(db,runtime->identity->fingerprint);
        if (runtime->simulator) {
            auto& radio = *runtime->simulator;
            if (radio.nodes.size() >= 64) return PL_QUOTA;
            runtime->node = radio.next_node++;
            radio.nodes.emplace(runtime->node, runtime.get());
        }
        *output = runtime.release();
        return PL_OK;
    });
}
void pl_destroy(pl_runtime* runtime) {
    if (runtime && runtime->simulator) runtime->simulator->remove(*runtime);
    delete runtime;
}
pl_result pl_start(pl_runtime* runtime) {
    if (!runtime) return PL_INVALID;
    if (!runtime->simulator && !runtime->host_transport) return PL_UNSUPPORTED;
    runtime->running = true;
    return PL_OK;
}
pl_result pl_stop(pl_runtime* runtime) {
    if (!runtime) return PL_INVALID;
    runtime->running = false;
    pl::disconnect_links(*runtime);
    return PL_OK;
}
uint32_t pl_capabilities(const pl_runtime* runtime) {
    if (!runtime) return 0;
    if (runtime->simulator) {
#ifdef PL_WITH_VOICE
        return PL_CAP_SIMULATOR | PL_CAP_VOICE;
#else
        return PL_CAP_SIMULATOR;
#endif
    }
    if (!runtime->host_transport) return 0u;
#ifdef PL_WITH_VOICE
    return PL_CAP_HOST_TRANSPORT | PL_CAP_VOICE;
#else
    return PL_CAP_HOST_TRANSPORT;
#endif
}
pl_result pl_register_service(pl_runtime* runtime, const pl_service_config* config,
                              pl_service** output) {
    if (!output) return PL_INVALID;
    *output = nullptr;
    if (!runtime || !config || config->size < sizeof(*config) ||
        config->abi_version != PL_ABI_VERSION || !config->major || config->schema_count > 32 ||
        (config->schema_count && !config->schemas) || (config->receive_flags & ~PL_AUTO_TEXT))
        return PL_INVALID;
    const auto id = pl::from_c<pl::Id>(config->id);
    if (id == pl::Id{}) return PL_INVALID;
    if (runtime->services.contains(id)) return PL_CONFLICT;
    if (runtime->services.size() == pl::max_services) return PL_QUOTA;
    return pl::boundary([&] {
        auto service = std::make_unique<pl_service>();
        service->owner = runtime;
        service->id = id;
        service->major = config->major;
        service->quota = config->quota_bytes ? std::min<std::uint64_t>(config->quota_bytes, pl::default_quota)
                                             : pl::default_quota;
        service->receive_flags = config->receive_flags;
        for (unsigned i = 0; i < config->schema_count; ++i) {
            const auto& schema = config->schemas[i];
            if (!schema.id || !schema.version) return PL_INVALID;
            std::string name;
            for (const char* c = schema.id; *c; ++c) {
                if (name.size() == 128 || *c < 33 || *c > 126) return PL_INVALID;
                name.push_back(*c);
            }
            if (name.empty() || !service->schemas.emplace(std::move(name), schema.version).second)
                return PL_INVALID;
        }
        runtime->store->load_policy(id,service->verified,service->blocked);
        auto [entry, inserted] = runtime->services.emplace(id, std::move(service));
        if (!inserted) return PL_CONFLICT;
        *output = entry->second.get();
        return PL_OK;
    });
}
pl_result pl_unregister_service(pl_service* service) {
    if (!service) return PL_INVALID;
    const auto id = service->id;
    auto& owner = *service->owner;
    owner.services.erase(id);
    pl::disconnect_links(owner);
    return PL_OK;
}
pl_result pl_set_discoverable(pl_service* service, uint32_t enabled) {
    if (!service || enabled > 1) return PL_INVALID;
    const bool visible = enabled != 0;
    if (service->visible != visible) {
        service->visible = visible;
        pl::disconnect_links(*service->owner);
    }
    return PL_OK;
}
