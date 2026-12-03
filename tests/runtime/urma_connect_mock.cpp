// CPU-only lifecycle doubles. No kernel launch or SHMEM data-plane APIs supplied.
#include <acl/acl.h>
#include <host/init/shmem_host_init.h>
#include <host/shmem_host_def.h>
#include <host_device/shmem_common_types.h>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <unistd.h>

extern "C" {
aclshmem_device_host_state_t g_state{};
}
namespace {
bool failure(const char* name)
{
    const char* value = std::getenv("URMA_MOCK_FAILURE");
    return value && std::strcmp(value, name) == 0;
}
int call(const char* name)
{
    std::cout << "{\"event\":\"mock_call\",\"name\":\"" << name << "\"}" << std::endl;
    return failure(name) ? 17 : 0;
}
}
int aclInit(const char*) { return call("acl_init"); }
int aclFinalize() { return call("acl_finalize"); }
int aclrtSetDevice(int32_t) { return call("set_device"); }
int aclrtResetDevice(int32_t) { return call("reset_device"); }
const char* aclrtGetSocName() { return "Ascend950Mock"; }
int aclshmemx_init_status() { return ACLSHMEM_STATUS_NOT_INITIALIZED; }
int aclshmemx_set_qp_num(data_op_engine_type_t engine, uint32_t count)
{
    return engine == ACLSHMEM_DATA_OP_UDMA && count == 1 ? 0 : 19;
}
int aclshmemx_init_attr(int mode, aclshmemx_init_attr_t* attr)
{
    if (failure("hang")) {
        while (true) pause();
    }
    if (mode != ACLSHMEMX_INIT_WITH_DEFAULT || attr->option_attr.version != ACLSHMEM_INIT_ATTR_VERSION ||
        attr->option_attr.data_op_engine_type != ACLSHMEM_DATA_OP_UDMA ||
        attr->runtime_config.udma_shared_jetty != ACLSHMEM_CONFIG_DISABLED) return 19;
    g_state.mype = attr->my_pe;
    g_state.npes = attr->n_pes;
    for (int peer = 0; peer < g_state.npes; ++peer)
        g_state.topo_list[peer] = failure("mte_only") ? ACLSHMEM_TRANSPORT_MTE : ACLSHMEM_TRANSPORT_UDMA;
    return call("shmem_init");
}
int aclshmemx_get_qp_num(data_op_engine_type_t, uint32_t* count)
{
    *count = 1;
    return 0;
}
int aclshmemx_get_qp_net_layer(data_op_engine_type_t, int, uint32_t, aclshmemx_net_layer_t* layer)
{
    *layer = ACLSHMEM_NET_LAYER_0;
    return failure("route_query") ? 23 : 0;
}
int aclshmem_finalize() { return call("shmem_finalize"); }
