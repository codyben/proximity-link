#include <proximitylink.h>
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

int main(void) {
    pl_config config = {sizeof(pl_config), PL_ABI_VERSION, 0, 0, 0};
    pl_runtime* runtime = 0;
    CHECK(pl_abi_version() == PL_ABI_VERSION);
    CHECK(pl_create(&config, &runtime) == PL_OK && runtime);
    CHECK(pl_capabilities(runtime) == 0);
    CHECK(pl_start(runtime) == PL_UNSUPPORTED);
    const pl_schema schema = {"inventory", 1};
    pl_service_config service = {sizeof(pl_service_config), PL_ABI_VERSION, {{1}}, 1, 1, &schema, 0, 0};
    pl_service* handle = 0;
    CHECK(pl_register_service(runtime, &service, &handle) == PL_OK && handle);
    CHECK(pl_set_discoverable(handle, 1) == PL_OK);
    pl_service* duplicate = 0;
    CHECK(pl_register_service(runtime, &service, &duplicate) == PL_CONFLICT && !duplicate);
    CHECK(pl_unregister_service(handle) == PL_OK);
    pl_destroy(runtime);
    return 0;
}
