// Copyright (c) 2026, SilentEmotion
// Host connection probe; deliberately independent of Session's device barrier.
#include <acl/acl.h>
#include <host/init/shmem_host_init.h>
#include <host/shmem_host_def.h>
#include <host_device/shmem_common_types.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
int integer(const char* text, int low, int high)
{
    char* end = nullptr;
    errno = 0;
    const long value = std::strtol(text, &end, 10);
    if (errno || end == text || *end || value < low || value > high)
        throw std::invalid_argument("invalid numeric argument");
    return static_cast<int>(value);
}

void check(int status, const char* operation)
{
    if (status != 0)
        throw std::runtime_error(std::string(operation) + " status=" + std::to_string(status));
}

void stage(int rank, const char* phase)
{
    std::cout << "{\"event\":\"stage\",\"rank\":" << rank << ",\"phase\":" << std::quoted(phase) << "}" << std::endl;
}
}  // namespace

int main(int argc, char** argv)
{
    int rank = -1, world = 0, device = -1;
    int verified = 0;
    int finalize_status = 0, reset_status = 0, acl_finalize_status = 0;
    bool acl_started = false, device_selected = false, shmem_started = false;
    std::string error;
    try {
        if (argc != 7) throw std::invalid_argument("expected: rank world device endpoint timeout heap_mib");
        world = integer(argv[2], 2, 16);
        rank = integer(argv[1], 0, world - 1);
        device = integer(argv[3], 0, 15);
        const int timeout = integer(argv[5], 1, 300);
        const int heap_mib = integer(argv[6], 2, 1024);
        const std::string endpoint = argv[4];
        if (endpoint.size() >= ACLSHMEM_MAX_IP_PORT_LEN || endpoint.rfind("tcp://127.0.0.1:", 0) != 0)
            throw std::invalid_argument("bootstrap must use local TCP endpoint");
        integer(endpoint.c_str() + std::strlen("tcp://127.0.0.1:"), 1024, 65535);
        if (aclshmemx_init_status() != ACLSHMEM_STATUS_NOT_INITIALIZED)
            throw std::runtime_error("SHMEM already initialized");

        stage(rank, "acl_init");
        check(aclInit(nullptr), "aclInit");
        acl_started = true;
        stage(rank, "set_device");
        check(aclrtSetDevice(device), "aclrtSetDevice");
        device_selected = true;
        const char* soc = aclrtGetSocName();
        if (!soc || std::string(soc).rfind("Ascend950", 0) != 0)
            throw std::runtime_error("probe requires Ascend950");

        aclshmemx_init_attr_t attr{};  // Keep the pinned SDK's layout version.
        aclshmemx_uniqueid_t uid{};
        attr.my_pe = rank;
        attr.n_pes = world;
        attr.local_mem_size = static_cast<uint64_t>(heap_mib) << 20U;
        std::memcpy(attr.ip_port, endpoint.c_str(), endpoint.size() + 1);
        attr.comm_args = &uid;
        attr.option_attr.data_op_engine_type = ACLSHMEM_DATA_OP_UDMA;
        attr.option_attr.shm_init_timeout = timeout;
        attr.option_attr.shm_create_timeout = timeout;
        attr.option_attr.control_operation_timeout = timeout;
        attr.runtime_config.udma_shared_jetty = ACLSHMEM_CONFIG_DISABLED;
        check(aclshmemx_set_qp_num(ACLSHMEM_DATA_OP_UDMA, 1), "set UDMA QP count");
        // A fresh process has dense admission by default; no sparse peer masks.
        stage(rank, "shmem_init");
        check(aclshmemx_init_attr(ACLSHMEMX_INIT_WITH_DEFAULT, &attr), "aclshmemx_init_attr");
        shmem_started = true;

        stage(rank, "verify_peer_routes");
        uint32_t qp_count = 0;
        check(aclshmemx_get_qp_num(ACLSHMEM_DATA_OP_UDMA, &qp_count), "get UDMA QP count");
        if (qp_count != 1) throw std::runtime_error("expected exactly one QP per peer");
        const auto* state = static_cast<const aclshmem_device_host_state_t*>(dlsym(RTLD_DEFAULT, "g_state"));
        if (!state || state->mype != rank || state->npes != world)
            throw std::runtime_error("cannot verify pinned SHMEM topology state");
        for (int peer = 0; peer < world; ++peer) {
            if (peer == rank) continue;
            aclshmemx_net_layer_t layer = ACLSHMEM_NET_LAYER_DEFAULT;
            const int status = aclshmemx_get_qp_net_layer(ACLSHMEM_DATA_OP_UDMA, peer, 0, &layer);
            const bool udma = (state->topo_list[peer] & ACLSHMEM_TRANSPORT_UDMA) != 0;
            const bool valid = udma && status == 0 &&
                (layer == ACLSHMEM_NET_LAYER_0 || layer == ACLSHMEM_NET_LAYER_1);
            verified += valid;
            std::cout << "{\"event\":\"peer\",\"rank\":" << rank << ",\"peer\":" << peer
                      << ",\"qp\":0,\"udma\":" << (udma ? "true" : "false") << ",\"query_status\":" << status
                      << ",\"net_layer\":" << static_cast<uint32_t>(layer)
                      << ",\"verified\":" << (valid ? "true" : "false") << "}" << std::endl;
        }
        if (verified != world - 1) throw std::runtime_error("one or more peers lack a verified UDMA route");
    } catch (const std::exception& exception) {
        error = exception.what();
    }

    // No Session::close, device barrier, put/get, quiet, notification or kernel launch.
    // The pinned SDK finalizer begins with a Host bootstrap barrier.
    if (shmem_started) {
        stage(rank, "shmem_finalize");
        finalize_status = aclshmem_finalize();
    }
    if (device_selected) {
        stage(rank, "reset_device_context");
        reset_status = aclrtResetDevice(device);  // Release this process's ACL context.
    }
    if (acl_started) {
        stage(rank, "acl_finalize");
        acl_finalize_status = aclFinalize();
    }
    const bool passed = error.empty() && finalize_status == 0 && reset_status == 0 && acl_finalize_status == 0;
    std::cout << "{\"event\":\"result\",\"rank\":" << rank << ",\"device\":" << device
              << ",\"world\":" << world << ",\"passed\":" << (passed ? "true" : "false")
              << ",\"verified_peers\":" << verified << ",\"shmem_initialized\":" << (shmem_started ? "true" : "false")
              << ",\"finalize_status\":" << finalize_status << ",\"reset_status\":" << reset_status
              << ",\"acl_finalize_status\":" << acl_finalize_status << ",\"error\":" << std::quoted(error)
              << "}" << std::endl;
    return passed ? 0 : 1;
}
