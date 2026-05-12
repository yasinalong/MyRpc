# MyMprpc

MyMprpc 是一个基于 C++ 的分布式 RPC 框架练手项目。它使用 Protobuf 定义服务接口与数据结构，服务端将服务注册到 ZooKeeper，客户端再通过 ZooKeeper 获取服务地址并完成远程调用。

项目中已经包含了一个完整示例：服务端提供 `UserServiceRpc` 的 `Login` 接口，客户端通过 `MprpcChannel` 像调用本地方法一样发起 RPC 请求。

## 项目亮点

- 使用 Protobuf 定义 RPC 协议和服务接口。
- 基于 ZooKeeper 实现服务注册与服务发现。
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
- `bin/`：运行时配置文件和生成的可执行文件输出目录。
- `build/`：CMake 构建目录。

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
```

构建完成后，可执行文件会输出到 `bin/` 目录下：

- `bin/provider`
- `bin/consurmer`

## 配置文件

服务启动时需要传入配置文件路径，框架会从配置文件中读取 RPC 服务地址和 ZooKeeper 地址。示例配置文件位于 `bin/test.config`：

```ini
rpcserverip=127.0.0.1
rpcserverport=8888
zookeeperip=127.0.0.1
zookeeperport=2181
```

## 运行示例

### 1. 启动 ZooKeeper

确保本机 ZooKeeper 已启动，并监听配置中的地址和端口。

### 2. 启动服务端

在项目根目录执行：

```bash
./bin/provider -i bin/test.config
```

服务端会把 `UserServiceRpc/Login` 注册到 ZooKeeper，并监听 `rpcserverip:rpcserverport`。

### 3. 启动客户端

另开一个终端执行：

```bash
./bin/consurmer -i bin/test.config
```

客户端会：

1. 通过 Protobuf 组装 `LoginRequest`。
2. 通过 `MprpcChannel` 创建 RPC 请求头并序列化请求体。
3. 通过 ZooKeeper 查询服务地址。
4. 与服务端建立 TCP 连接并接收 `LoginResponse`。

## 示例协议

示例服务定义在 `example/user.proto` 中：

```proto
service UserServiceRpc
{
	rpc Login(LoginRequest) returns(LoginResponse);
}
```

服务端示例在 `example/callee/userservice.cc`，客户端示例在 `example/caller/calluserservice.cc`。
