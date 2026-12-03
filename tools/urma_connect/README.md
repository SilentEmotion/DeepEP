# URMA Host 建联探针

在一台 Ascend950 服务器上运行 16 个 Host 进程，每个进程绑定一张 NPU，
为其余 15 个 peer 各申请一条 UDMA QP。用于检查 DeepEP 使用的 SHMEM/HCOMM
初始化和 URMA 建联是否可用。

允许 ACL 初始化、SDK 内部内存分配和清零、注册、TCP bootstrap、Channel 建联与
状态查询。探针不调用 kernel launch、设备 barrier、put/get、quiet 或测试数据发送。
不创建 DeepEP Session，也不调用 Dispatch/Combine。SHMEM 的建联控制消息和
元数据交换属于初始化流程；此工具不验证数据传输正确性或性能。

依赖 CANN 9.3.0、DeepEP 锁定的 SHMEM `b41a8fa` 头文件及同一构建的
`libshmem.so`。使用普通 C++ 编译器，无需编译 wheel 或设备 kernel：

```bash
source /usr/local/Ascend/cann-9.3.0/set_env.sh
cmake -S tools/urma_connect -B build/urma-connect \
  -DSHMEM_INCLUDE_DIR=/path/to/shmem/include \
  -DSHMEM_LIBRARY=/path/to/shmem/lib/libshmem.so
cmake --build build/urma-connect -j4
```

头文件和库也可以来自同一 DeepEP wheel 内打包的 SDK。
编译和 `run.py --help` 不初始化设备。实际运行前确认所选设备空闲，且 bootstrap
端口可用。请勿在其他任务占用设备时启动：

```bash
python3 tools/urma_connect/run.py \
  --binary build/urma-connect/urma_connect_probe \
  --devices 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15 \
  --port 19291 --timeout 120 --heap-mib 32 \
  --output /path/to/new-urma-connect-result
```

每次使用新的输出目录。`rankN.stdout` 记录阶段和各 peer/QP 的 UDMA 标记、网络层
查询状态；`rankN.stderr` 保留 SDK 日志；`summary.json` 汇总全部 rank 的结果。
进程仅在 SHMEM 初始化成功、QP 数为 1、每个 peer 均有 UDMA 拓扑标记且网络层
查询成功、最后清理成功时报告通过。SHMEM 初始化内部等待 HCOMM Channel READY；
这些结果不是独立的第二次 HCOMM 状态采样，也不证明远端已经消费数据。

该探针保留默认网络层选择，关闭 shared jetty，并只启用 UDMA。
不会把 MTE/RoCE 或普通 bootstrap 成功算作 URMA 成功。它不使用 RoCE 的硬编码
SGID 索引，URMA EID/路由选择交给 SDK。

退出时直接调用 pinned SHMEM 的 Host finalize，再释放本进程 ACL 上下文。
如果某 rank 在集体初始化或清理期间异常退出，其余 rank 可能等待至超时；launcher
在整体超时后只终止自己启动的进程组，并将此次尝试记为失败。超时不代表资源已正常清理，
应检查日志和设备占用，不能自动重跑。没有 kernel 执行和测试数据发送的证据范围为
探针及已核对的 pinned SHMEM Host 调用路径；CANN/HCOMM 二进制内部行为未独立跟踪。
