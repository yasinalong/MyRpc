# MyMprpc

MyMprpc 是一个基于 C++ 的分布式 RPC 框架。它使用 Protobuf 定义服务接口与数据结构，使用 ZooKeeper 完成实例级服务注册与发现，并通过自研 v2 帧协议在长连接上并发执行 Unary RPC。

项目中已经包含了一个完整示例：服务端提供 `UserServiceRpc` 的 `Login` 接口，客户端通过 `MprpcChannel` 像调用本地方法一样发起 RPC 请求。

## 项目亮点

- 使用 Protobuf 定义 RPC 协议和服务接口。
- v2 对称帧协议：`request_id`、结构化状态码、Metadata、大小限制和增量解码。
- 客户端按 endpoint 复用长连接，支持并发请求关联、背压、Keepalive、断线退避。
- 基于 ZooKeeper Watch 和本地快照实现多实例发现，内置线程安全 Round Robin。
- 支持默认 3 秒超时、deadline、主动取消、幂等有界重试和故障实例临时摘除。
- 提供客户端/服务端拦截器、指标和传输凭证扩展接口。
- 封装 `RpcProvider`、`MprpcChannel`、`MprpcController` 等核心组件。
- 依赖自研的 `mymuduo` 网络库，完成 TCP 通信和事件循环。
- 支持通过配置文件启动服务，便于本地调试和扩展。

## 技术栈

- C++
- CMake
- Protobuf
- ZooKeeper
- mymuduo 网络库

## 目录说明

- `src/`：框架核心代码。
- `src/include/`：框架头文件。
- `src/mymuduo/`：依赖的网络库实现。
- `example/`：RPC 示例代码，包含服务端和客户端。
- `bin/`：示例运行时配置文件目录；生成的可执行文件位于 `build/bin/`。
- `benchmarks/`：RPC 压测客户端与无外部注册中心依赖的基准服务端。
- `tests/`：协议、Controller、治理、长连接、Channel、Provider 和运行时原语测试。

## 编译环境

建议提前安装以下依赖：

- `cmake`
- `protobuf` 与 `protoc`
- `zookeeper` 开发库
- `g++` 或其他支持 C++ 的编译器

如果你在 Ubuntu / Debian 上开发，可以参考下面的安装方向：

```bash
sudo apt update
sudo apt install cmake g++ protobuf-compiler libprotobuf-dev libzookeeper-mt-dev
```

## 构建项目

在项目根目录执行：

```bash
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
```

构建完成后，可执行文件会输出到当前构建目录的 `bin/` 子目录：

- `build/bin/provider`
- `build/bin/consurmer`

## 配置文件

服务启动时需要传入配置文件路径，框架会从配置文件中读取 RPC 服务地址和 ZooKeeper 地址。示例配置文件位于 `bin/test.config`：

```ini
rpcserverip=127.0.0.1
rpcserverport=8888
zookeeperip=127.0.0.1
zookeeperport=2181
rpcversion=v2
rpczone=local
rpciothreads=4
rpcmaxinflight=4096
rpcworkerthreads=4
rpcworkerqueuesize=4096
```

服务端运行时配置：

| 配置项 | 默认值 | 作用 |
|---|---:|---|
| `rpciothreads` | 4 | mymuduo I/O 线程数 |
| `rpcmaxinflight` | 4096 | Provider 允许的最大在途调用数 |
| `rpcworkerthreads` | `max(4, hardware_concurrency)` | 执行业务方法的工作线程数 |
| `rpcworkerqueuesize` | 4096 | 有界业务任务队列容量 |
| `rpcversion` | `v2` | 注册到服务实例的版本信息 |
| `rpczone` | 空 | 注册到服务实例的可用区信息 |

客户端通过 `MprpcChannelOptions` 程序化配置，默认调用超时 3 秒、连接超时 2 秒、每个 endpoint 最多 1024 个在途请求、64 MiB 待发送字节，最多 2 次有界重试。重试只对显式标记幂等、且符合安全条件的调用生效。

## 运行示例

### 1. 启动 ZooKeeper

确保本机 ZooKeeper 已启动，并监听配置中的地址和端口。

### 2. 启动服务端

在项目根目录执行：

```bash
./build/bin/provider -i bin/test.config
```

服务端会把 `UserServiceRpc` 实例注册到 `/mprpc/services/UserServiceRpc/instances/{instance_id}`，并监听 `rpcserverip:rpcserverport`。

### 3. 启动客户端

另开一个终端执行：

```bash
./build/bin/consurmer -i bin/test.config
```

客户端会：

1. 通过 Protobuf 组装 `LoginRequest`。
2. 通过 `MprpcChannel` 创建带 request ID、deadline 和 metadata 的 v2 请求帧。
3. 从 Resolver 本地快照选择服务实例；ZooKeeper Watch 在后台更新快照。
4. 复用 endpoint 长连接并接收带状态码的 `LoginResponse` 响应帧。

协议实现见 `src/rpcprotocol.cc`，客户端长连接见 `src/clienttransport.cc`，服务注册与发现见 `src/zookeeperutil.cc`。

## 基准与 Sanitizer

构建基准程序：

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DMPRPC_BUILD_BENCHMARKS=ON
cmake --build build-release -j
./build-release/bin/rpc_benchmark_server -i benchmarks/benchmark.config
# 另一个终端
MPRPC_BENCH_ENDPOINT=127.0.0.1:18991 ./build-release/bin/rpc_benchmark -i benchmarks/benchmark.config
```

基准路径使用静态 Resolver，不依赖 ZooKeeper，用于单独测量 RPC 数据面。ASAN/UBSAN 和 TSAN 建议分别使用独立构建目录，避免库产物相互覆盖。

## 生命周期约束

- `RpcProvider` 应在调用 `Run()` 的线程构造；`Run()` 会阻塞直到 `Stop()` 让事件循环退出。
- 业务 `google::protobuf::Service` 必须比 Provider 注册期更长；`NotifyService()` 不接管指针所有权。
- 优雅停机顺序为：注销服务实例、停止接受新调用、等待在途调用，宽限到期后终止剩余调用并关闭连接。

## 示例协议

线上帧固定使用 24 字节网络序头部：

```text
+----------+---------+------+-------+------------+-----------+------------+
| magic 4B | ver 1B  | type | flags | header_len | body_len  | request_id |
|          |         | 1B   | 2B    | 4B         | 4B       | 8B         |
+----------+---------+------+-------+------------+-----------+------------+
```

示例服务定义在 `example/user.proto` 中：

```proto
service UserServiceRpc
{
	rpc Login(LoginRequest) returns(LoginResponse);
}
```

服务端示例在 `example/callee/userservice.cc`，客户端示例在 `example/caller/calluserservice.cc`。
