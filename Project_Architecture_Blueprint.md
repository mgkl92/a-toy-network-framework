# Project Architecture Blueprint — a-toy-network-framework

> **生成时间**: 2026-12-19（同日修订：目录按模块重组后更新路径、D5/D9 状态与 Phase 1）
> **分析基线**: 分支 `refact`（`e38030e` 之后的目录重组提交）
> **分析范围**: `include/mgkl/` `src/` `tls/` `example/` `test/` `bench/` 与 CMake 构建
> **文档目的**: 作为重构前的架构现状基线（As-Is）与目标架构（To-Be）指南，供后续重构分阶段执行和回归验收使用。

---

## 1. 架构检测与分析

### 1.1 技术栈（自动检测结果）

| 维度 | 实际选择 | 证据 |
| --- | --- | --- |
| 语言 | C++17，禁用扩展（`CMAKE_CXX_EXTENSIONS OFF`） | `CMakeLists.txt` |
| 平台 | Linux only（epoll / eventfd / timerfd / signalfd / sendfile / accept4） | `src/reactor/event_loop.cc`, `src/reactor/epoll_poller.cc`, `src/reactor/signal_source.cc`, `src/net/tcp_connection.cc` |
| 并发模型 | 单线程事件循环 + `one loop per thread` + 主从 Reactor（`EventLoopThreadPool`） | `include/mgkl/reactor/event_loop.h`, `src/reactor/event_loop_thread_pool.cc` |
| I/O 多路复用 | `EPollPoller`（水平触发，LT）；`Poller` 抽象仅为 io_uring 预留接缝 | `src/reactor/default_poller.cc`, `src/reactor/epoll_poller.cc` |
| 网络能力 | TCP 服务端/客户端、UDP 端点、自研简化 ARQ、HTTP/1.1、服务端 TLS 1.2/1.3 | `include/mgkl/**/*.h`, `tls/include/mgkl/tls/*.h` |
| 加密 | OpenSSL 仅在 `mgkl_tls` 共享库中使用，通过 memory BIO 做 TLS 会话适配 | `tls/CMakeLists.txt`, `tls/src/tls_session.cc` |
| 测试 | doctest（单头文件内嵌），真实定时器、真实 loopback socket，ASan/UBSan/TSan | `test/`, `CMakeLists.txt` |
| 构建 | CMake ≥ 3.14，2 个共享库（`mgkl_core`/`mgkl_tls`）+ 7 个可执行目标（example 3、test 1、bench 3） | `CMakeLists.txt` 及各子目录 |
| 日志 | 同步全局 `Logger`（stdout/sink）+ 可选 `AsyncLogging` 双缓冲线程 | `include/mgkl/log/logger.h`, `src/log/async_logging.cc` |
| 外部依赖 | 仅 OpenSSL（TLS 目标）、pthread；KCP 仅作为 bench 对照被 vendor | `tls/CMakeLists.txt`, `bench/CMakeLists.txt`, `bench/kcp/` |

### 1.2 架构模式判定

**主模式：事件驱动 + Reactor 模式（muduo 风格 one-loop-per-thread，主从 Reactor）**

**辅模式：分层适配器架构（Layered / Ports & Adapters 的轻量形态）**

```text
应用/示例/测试
   ↓ 回调注册（std::function）
协议层（Codec / HTTP / ARQ）
   ↓ 会话抽象（HttpSession / HttpTransport / DgramEndpoint）
传输层（TcpServer / TcpConnection / Connector / TcpClient / Acceptor）
   ↓ Channel 事件抽象
Reactor 核心（EventLoop / Channel / Poller / EPollPoller / Timer / Signal）
   ↓ POSIX / Linux 系统调用
```

判定依据：

- **目录与命名空间**：全部代码在 `namespace mgkl`；公开头按模块位于 `include/mgkl/{base,reactor,net,codec,http,log}/`，`src/` 同构；TLS 独立为 `tls/include/mgkl/tls/` + `tls/src/`；`example/`/`test/`/`bench/` 作为消费者。目录按模块而非按架构层划分。
- **依赖方向**：目标级依赖为 `mgkl::core` ← `mgkl::tls`、examples、tests、bench；`mgkl::core` 不依赖 OpenSSL。文件级依赖以“上层 include 下层”为主（详见第 5 节）。
- **抽象/实现分离**：`Poller` 抽象 + `EPollPoller` 实现；`Codec` 抽象 + `LengthPrefixedCodec`/`HttpCodec`；`HttpSession`/`HttpTransport` 抽象 + `PlainSession`/`TlsSession`、`TcpServerTransport`/`TlsServerTransport`。
- **通信机制**：以回调（`std::function` + `TcpConnectionPtr`/`HttpSessionPtr`）为主；跨线程通过 `EventLoop::RunInLoop/QueueInLoop`（eventfd 唤醒）编组；无消息总线、无协程、无 Future 管道。
- **不是 Clean Architecture / DDD**：没有领域实体/用例层，`Status` 是轻量返回码，业务 handler 以 lambda 注入。

### 1.3 代码规模快照

| 区域 | 文件数 | 行数（约） | 说明 |
| --- | --- | --- | --- |
| `include/mgkl/` 核心公开头 | 39 | 2,481 | 按 6 模块分组（base 8 / reactor 9 / net 10 / codec 2 / http 7 / log 3），无 public/internal 目录之分 |
| `src/` 核心实现 | 32 | 4,591 | 与 `include/mgkl/` 的 6 模块同构；编译为 `libmgkl_core.so` |
| `tls/` | 6 源/头（+CMake） | 743 | `tls/include/mgkl/tls/` 2 个公开头 + `tls/src/`（含内部 `tls_session.*`）；编译为 `libmgkl_tls.so` |
| `test/` | 13 个测试套件文件 + `main.cc` | 2,248 | 不含 `doctest.h`（7,106 行）；`--count` 实测 83 cases（README 记录 559 assertions） |
| `example/` | 4 | 478 | testserver / http server / https server |
| `bench/` | 4 + KCP | ~1,800 | echo、sendfile fixture、UDP ARQ vs KCP、tsan 脚本 |

---

## 2. 架构总览

### 2.1 整体思路

框架围绕“**一个线程一个 `EventLoop`，一个 `EventLoop` 一个 `Poller`，每个连接固定归属一个 IO 线程**”构建：

1. `EventLoop` 是调度中心：持有 `Poller`、跨线程队列、`eventfd` 唤醒通道、周期 `timerfd` 驱动的时间轮、`WallClock` 注入点。
2. `Channel` 是 fd 与其感兴趣事件/回调的绑定单元；`Poller` 只负责事件就绪通知，不执行业务。
3. `Acceptor` 在 base loop 上监听新连接，`TcpServer` 通过 `EventLoopThreadPool` 轮询选择 IO loop，把新连接交给 `TcpConnection`。
4. 传输层之上，`Codec`（帧解码/编码）与 `HttpSession`/`HttpTransport`（协议无关会话/传输抽象）负责把字节流抬升为协议消息。
5. TLS 是 `mgkl_tls` 库内的适配层：`TlsSession` 实现 `HttpSession`，在 `TcpConnection` 之上用 OpenSSL memory BIO 做握手/加解密；`mgkl_core` 保持无 OpenSSL 依赖。
6. UDP/ARQ 独立于 TCP 栈：`DgramEndpoint` 封装非阻塞 UDP 收发，`ArqSession` 在其上实现单 peer 的可靠传输。
7. 横切设施：`TimeWheel` + `WallClock`（定时/墙钟）、`SignalSource`（signalfd 优雅退出）、`Logger`/`AsyncLogging`/`LogFile`（日志）。

### 2.2 显式与隐式架构原则

| 原则 | 体现 | 执行方式 |
| --- | --- | --- |
| 线程亲和性（thread affinity） | 所有连接/Channel/定时器/日志滚动绑定所属 loop 线程 | 入口 `AssertInLoopThread()` → `LOG_FATAL`（release 仍生效）；程序不变式用 `assert()` |
| 生命周期由 `shared_ptr` 管理连接 | `TcpConnection : enable_shared_from_this`；Channel `Tie()` 用 `weak_ptr` 防止回调期间对象被销毁 | 工厂 `TcpConnection::Create`；跨线程 lambda 捕获 `shared_from_this()` |
| 错误分层 | 启动/校验失败返回 `Status`/`CodecStatus`/解析状态；编程错误/线程违规 `LOG_FATAL`/`assert` | 构造失败通过 `Ok()/Error()` 暴露 |
| 无全局状态泄漏 | 头文件不用 `using` 指令、不向全局命名空间放符号；`Logger::Instance()` 是唯一受控单例，支持独立实例与 sink | 文件内 `static`/匿名命名空间 |
| 平台红利最大化 | 直接用 Linux 原语，不做可移植抽象层 | `Poller` 只保留单一 epoll 后端 |
| 依赖隔离 | OpenSSL 仅在 `mgkl_tls`；`mgkl_core` 只依赖 pthread | CMake target 边界 |
| 回调驱动、无异常传播 | 热路径不抛异常；错误通过返回值或关闭连接事件传播 | API 注释中的线程/生命周期契约 |

### 2.3 架构边界

- **模块边界**：`mgkl::core`（无 OpenSSL） / `mgkl::tls`（OpenSSL）/ consumers。
- **线程边界**：base loop（accept、TcpServer 连接表）与 N 个 IO loop（连接读写、HTTP/TLS 会话状态、Timer、Signal）；`Win` 类跨线程唯一通道是 `EventLoop::QueueInLoop` 与 `Poster`。
- **会话边界**：`HttpServer` 只看 `HttpSession`/`HttpTransport`，理论上不感知 `TcpConnection`/`SSL`。实际实现中 `src/http/http_server.cc` 直接包含 `include/mgkl/net/tcp_connection.h`/`include/mgkl/net/tcp_server.h` 来提供默认明文传输（见 5.2 违规项）。
- **协议层边界**：`Codec` 依赖 `Buffer`，不依赖连接；`LengthPrefixedCodec` 与 `HttpCodec` 可独立单元测试。

---

## 3. 架构可视化

### 3.1 组件图（C4-L2 风格）

```mermaid
flowchart TB
    subgraph App["应用层 / Consumers"]
        EX1["example/test_server<br/>游戏帧 demo"]
        EX2["example/http_server<br/>HTTP demo"]
        EX3["example/https_server<br/>HTTPS demo"]
        TEST["test/mgkl_tests<br/>doctest"]
        BENCH["bench/*<br/>echo / udp_arq"]
    end

    subgraph TLS["mgkl_tls (OpenSSL)"]
        TC["TlsContext"]
        TS["TlsSession : HttpSession"]
        HT["HttpsServer : HttpServer"]
        TST["TlsServerTransport : HttpTransport"]
        HT --> TST
        TST --> TS
        TST --> TC
    end

    subgraph CORE["mgkl_core (Linux, no OpenSSL)"]
        subgraph HTTP["HTTP / 协议适配"]
            HS["HttpServer"]
            HP["HttpRequestParser"]
            HQ["HttpRequest / HttpResponse"]
            HC["HttpCodec : Codec"]
            LPC["LengthPrefixedCodec : Codec"]
        end
        subgraph SESS["会话/传输抽象"]
            HSE["HttpSession"]
            HTR["HttpTransport"]
            PT["PlainSession : HttpSession"]
            PTT["TcpServerTransport : HttpTransport"]
            DT["DgramEndpoint / DgramServer / DgramClient"]
            ARQ["ArqSession"]
        end
        subgraph TCP["TCP 传输"]
            SVR["TcpServer"]
            ACC["Acceptor"]
            CONN["TcpConnection"]
            CLI["TcpClient"]
            CTR["Connector"]
        end
        subgraph REACT["Reactor 核心"]
            EL["EventLoop"]
            CH["Channel"]
            PO["Poller / EPollPoller"]
            ELT["EventLoopThread / ThreadPool"]
            TW["TimeWheel"]
            WC["WallClock"]
            SS["SignalSource"]
        end
        subgraph BASE["基础组件"]
            BUF["Buffer"]
            ADDR["AnyAddress / Socket / ScopedFd"]
            LOG["Logger / AsyncLogging / LogFile"]
            ST["Status / Timestamp"]
        end
        HS --> HP
        HS --> HSE
        HS --> HTR
        HS -.->|"默认构造/实现依赖"| PTT
        HS -.->|"默认构造"| PT
        HP --> HQ
        HC --> HP
        PTT --> SVR
        PTT --> PT
        PT --> CONN
        ARQ --> DT
        SVR --> ACC
        SVR --> CONN
        SVR --> ELT
        CLI --> CTR
        CLI --> CONN
        CTR --> EL
        CONN --> EL
        CONN --> CH
        CONN --> BUF
        ACC --> CH
        EL --> PO
        EL --> TW
        EL --> WC
        EL --> CH
        ELT --> EL
        DT --> CH
        SS --> CH
        LOG -.->|"AsyncLogging::EnableDailyRoll"| EL
        ARQ --> EL
    end

    EX1 --> CORE
    EX2 --> CORE
    EX3 --> TLS
    TEST --> CORE
    TEST --> TLS
    BENCH --> CORE
    TLS --> CORE
```

### 3.2 分层依赖图（实际 include/链接方向）

```mermaid
flowchart LR
    L5["L5 应用/示例/测试/bench"] --> L4["L4 TLS 适配层 (tls/)"]
    L5 --> L3["L3 协议层 (HTTP / Codec / ARQ)"]
    L4 --> L3
    L4 --> L2["L2 传输层 (Tcp* / Dgram*)"]
    L3 --> L2
    L2 --> L1["L1 Reactor 核心 (EventLoop / Channel / Poller / Timer / Signal)"]
    L1 --> L0["L0 基础组件 (Buffer/Address/Socket/Status/Logger)"]
    L2 --> L0
    L3 --> L0
    L4 --> L0
```

**实际存在的跨层与反向依赖（重构关注点）**：

- `src/http/http_server.cc`（L3 实现文件）直接 include `include/mgkl/net/tcp_server.h`、`include/mgkl/net/tcp_connection.h`（L2），把 `PlainSession` 与 `TcpServerTransport` 内联在 HTTP 源文件中，虽然头文件边界干净，但实现文件承担了明文传输适配职责。
- `tls/src/https_server.cc`（L4）直接实现 `TlsServerTransport` 适配 `TcpServer` + `TcpConnection`（L2），并导出未在头文件声明的 `MakeTlsTransport` 符号（外部链接）。
- `Channel`（L1）`friend class EPollPoller`（具体后端）而非仅 `Poller`，使抽象层反向认识具体实现；新增 poller 后端需再改 `Channel`。
- `include/mgkl/net/tcp_server.h` 包含 `include/mgkl/net/acceptor.h`、`include/mgkl/reactor/channel.h`、`include/mgkl/base/buffer.h`、`include/mgkl/reactor/event_loop.h`、`include/mgkl/net/tcp_connection.h` 等，头文件传递依赖较重；消费者仅需 `TcpServer` 也会拉入整套 Reactor 声明。

### 3.3 线程模型

```mermaid
flowchart TB
    subgraph MAIN["主线程 / base loop"]
        BASE["EventLoop (base)<br/>Acceptor、TcpServer::connections_<br/>SignalSource、业务定时器"]
        POOL["EventLoopThreadPool<br/>轮询 GetNextLoop()"]
        BASE --> POOL
    end
    subgraph IO1["IO 线程 1..N"]
        L1["EventLoop (io)<br/>TcpConnection/<br/>Http SessionState /<br/>TlsSession / TimeWheel 定时器"]
    end
    subgraph LOGT["日志线程 (可选)"]
        AL["AsyncLogging::ThreadFunc<br/>双缓冲落盘 + LogFile"]
    end
    subgraph RESOLVE["短生命周期线程"]
        DNS["Connector getaddrinfo 线程<br/>(detach + weak_ptr + Poster)"]
    end
    POOL -->|"NewConnection: RunInLoop(ConnectEstablished)"| L1
    DNS -->|"Poster::Post -> QueueInLoop"| BASE
    BASE -.->|"eventfd Wakeup"| L1
    L1 -.->|"eventfd Wakeup"| BASE
    L1 -->|"Append 日志"| AL
    AL -->|"wall clock RunDailyAt 滚动"| BASE
```

- 每个 `EventLoop` 通过 `__thread t_loop_in_this_thread` 保证“一线程一 loop”。
- 连接回调、消息回调、定时器回调、`SignalSource` 回调都在其 loop 线程执行。
- `TcpClient::Connected()`、`Connector::active_`、`AsyncLogging` 状态使用 `std::atomic` 支持跨线程可读。
- `HttpServer::Stats` / `ArqSession::Stats` 通过原子计数或 loop 线程独占访问提供观测。

### 3.4 Reactor 事件流（连接建立 → 读 → 写 → 关闭）

```mermaid
sequenceDiagram
    participant Peer as 对端
    participant Acc as Acceptor(base loop)
    participant Srv as TcpServer
    participant IO as IO EventLoop
    participant Conn as TcpConnection
    participant App as 业务回调 (HTTP/TLS/Codec)

    Peer->>Acc: TCP 连接 (SYN/ACK 完成)
    Acc->>Acc: Channel::HandleEvent (EPOLLIN)
    Acc->>Srv: NewConnectionCallback(sockfd, peer)
    Srv->>Srv: GetNextLoop() 轮询选 IO loop
    Srv->>Conn: TcpConnection::Create(io_loop, ...)
    Srv->>Srv: connections_[name] = conn
    Srv->>IO: RunInLoop(ConnectEstablished)
    IO->>Conn: EnableReading + channel.Tie(shared_from_this)
    Conn->>App: connection_callback(conn) (Connected)

    Peer->>IO: 可读数据
    IO->>Conn: HandleRead -> Buffer::ReadFd
    Conn->>App: message_callback(conn, &input_buffer, ts)
    App->>Conn: Send(response)
    Conn->>Conn: SendInLoop: 先直接 send(MSG_NOSIGNAL)
    alt 内核缓冲已满
        Conn->>Conn: 剩余 Append 到 output_buffer, EnableWriting
        Conn->>App: (可选) high_water_mark_callback, 暂停 reading (背压)
        IO->>Conn: HandleWrite -> WriteFd 直至排空
        Conn->>Conn: DisableWriting, 恢复 reading
    end
    Conn->>App: write_complete_callback

    Peer->>IO: FIN / RST
    IO->>Conn: HandleRead n==0 / HandleError -> HandleClose
    Conn->>App: connection_callback(conn) (Disconnected)
    Conn->>Srv: close_callback(conn)
    Srv->>IO: QueueInLoop(ConnectDestroyed)
    Note over Conn: ConnectDestroyed 在 state 已是 kDisconnected 时不再重复回调
```

### 3.5 HTTP + TLS 会话数据流

```mermaid
sequenceDiagram
    participant C as 客户端
    participant TS as TlsSession (mgkl_tls)
    participant H as HttpServer::SessionState
    participant P as HttpRequestParser
    participant Hd as Handler

    C->>TS: TLS records (raw bytes)
    TS->>TS: TcpConnection message callback -> OnRaw -> BIO_write(rbio)
    TS->>TS: SSL_do_handshake / SSL_read -> plaintext_
    TS->>H: message_callback(plaintext_ Buffer, ts)
    loop 每连接解析循环
        H->>P: ParseFrame / Parse(buf)
        alt 半包
            P-->>H: kNeedMore (等待下次可读)
        else 完整请求
            P-->>H: kOk + HttpRequest
            H->>Hd: handler(request, &response)
            Hd-->>H: 填充 HttpResponse
            H->>H: response.ToString()
            H->>TS: HttpSession::Send(bytes)
            TS->>TS: SSL_write -> wbio -> FlushCiphertext
            TS->>C: TcpConnection::Send(ciphertext)
        end
    end
    TS->>H: close_callback (NotifyClosed)
    H->>H: OnClose: 取消 idle timer, 计数
```

明文路径完全同构：`PlainSession : HttpSession` 包住 `TcpConnection`，`TcpServerTransport : HttpTransport` 维护 `TcpConnection* → session` 映射；`HttpServer` 只依赖 `HttpSession`/`HttpTransport` 抽象。

### 3.6 定时、墙钟与日志流

```mermaid
flowchart LR
    TFD["timerfd (CLOCK_MONOTONIC, 100ms)"] --> TCH["Channel(timerfd)"]
    TCH --> EL["EventLoop::OnTimerTick"]
    EL --> TW["TimeWheel::AdvanceOneTick"]
    TW -->|"到期回调"| CB1["RunAfter / RunEvery / RunAt"]
    TW -->|"nextDelay 重算"| WC["WallClock (SystemWallClock / 注入)"]
    CB1 --> CB2["业务定时器 / Connector 看门狗 / ARQ RTO / HTTP idle timer"]
    WC --> CB3["RunDailyAt/Weekly/Monthly/Yearly"]
    CB3 --> ROLL["AsyncLogging::EnableDailyRoll -> LogFile::Roll"]
```

---

## 4. 核心架构组件

### 4.1 Reactor 核心：`EventLoop` / `Channel` / `Poller` / `EPollPoller`

- **职责**：事件注册、就绪分发、跨线程任务编组、线程亲和性断言、定时器门面；`Channel` 封装 fd 事件位图与四类回调（read/write/close/error）；`EPollPoller` 完成 `epoll_create1/epoll_ctl/epoll_wait`。
- **内部结构**：
  - `EventLoop`（`include/mgkl/reactor/event_loop.h:25`）：`Poller`（工厂注入）、`wakeup_fd_`+`wakeup_channel_`、`pending_functors_`+`mutex_`、`timerfd_`+`TimeWheel`+`WallClock`、`Poster`（`include/mgkl/reactor/event_loop.h:72`）。
  - `Channel`（`include/mgkl/reactor/channel.h:19`）：`events_/revents_/index_`，`friend class EPollPoller/Poller` 暴露内部簿记接口（`include/mgkl/reactor/channel.h:90-91`）。
  - `EPollPoller`（`include/mgkl/reactor/epoll_poller.h`）：`channels_` 从 `fd → Channel*`；`UpdateChannel` 在 `IsNoneEvent()` 时 `EPOLL_CTL_DEL` 并擦除（修复了悬垂指针）。
  - `FakePoller`/注入 `PollerFactory`、注入 `WallClock` 是现有测试缝。
- **交互模式**：`Channel::Update()` → `EventLoop::UpdateChannel` → `Poller`；`Channel::HandleEvent` 先按 `tie_` 提升 `shared_ptr` 再进入 `HandleEventWithGuard`。
- **演进点**：`Poller::NewDefaultPoller` 是唯一后端选择点；新增 io_uring 只需实现 `Poller`。但 `Channel` 当前 friend 具体类，且 `Channel` 暴露 `index_` 语义耦合到 epoll 注册簿记。

### 4.2 线程与调度：`EventLoopThread` / `EventLoopThreadPool` / `Thread`

- **职责**：`EventLoopThread` 在线程内构造栈上 `EventLoop` 并通过条件变量返回指针；`EventLoopThreadPool` 按轮询分配 IO loop；`Thread` 启动时用信号量等待 `tid_` 就绪。
- **内部结构**：`EventLoopThread` 持有 `EventLoop* loop_` + `exiting_`；析构时持锁 `Quit()` 后 `Join()`；`EventLoopThreadPool::GetNextLoop()` 断言 base loop 线程。
- **交互/演进**：`SetThreadNum` 目前仅支持启动前设置；池子不迁移连接、不做负载感知。重构可引入 `IoLoopGroup`（命名、统计、优雅 stopp）。

### 4.3 定时与墙钟：`TimeWheel` / `WallClock`

- **职责**：3 级 × 64 槽、tick=100ms（跨度约 7.28h）的分层时间轮；溢出链表每整跨度回收；重复任务通过 `NextDelay` 动态计算下一次延迟，支持夏令时漂移重算。
- **内部结构**：`entries_`（`TimerId → unique_ptr<Entry>`，取消惰性删除）、`buckets_[3][64]`、`overflow_`；`AdvanceOneTick` 顺序为“溢出回收 → 高→低级联 → L0 触发”（`src/reactor/time_wheel.cc`）。
- **EventLoop 门面**：`RunAfter/RunEvery/RunAt/Cancel` 及墙钟 `RunDailyAt/WeeklyAt/MonthlyAt/YearlyAt`（`include/mgkl/reactor/event_loop.h:97-119`）。
- **已知设计张力**：
  - `RunAt(Timestamp)` 用 `Timestamp::Now()`（`gettimeofday` 墙钟）计算相对延迟，而时间轮由 `CLOCK_MONOTONIC` 的 timerfd 驱动，墙钟跳变会直接偏移绝对定时语义（`src/reactor/event_loop.cc`）。
  - 桶槽级联精确性依赖内部不变式断言，单元测试以确定性 `AdvanceOneTick` 覆盖（`test/timer_test.cc`）。
- **扩展点**：注入 `WallClock` 可做假时钟测试墙钟调度；`EventLoop` 构造器接受 `(PollerFactory, shared_ptr<WallClock>)`。

### 4.4 TCP 服务端/客户端：`Acceptor` / `TcpServer` / `TcpConnection` / `Connector` / `TcpClient`

- **职责**：
  - `Acceptor`：非阻塞监听 socket + `Channel`；`Listen()` 监听并回读真实地址（支持 port=0）；`HandleRead` 负责 accept 及 `EMFILE`/可重试 errno 处理。
  - `TcpServer`：持有 `Acceptor` + `EventLoopThreadPool` + `connections_` 表；`Start()` 幂等（`started_` 原子 CAS）；析构时逐个在所属 loop `ConnectDestroyed` 并清空 close callback。
  - `TcpConnection`：连接状态机（`kConnecting/kConnected/kDisconnecting/kDisconnected`）；输入/输出 `Buffer`；发送直写 + 缓冲队列；高水位背压（暂停读）；`SendFile` 零拷贝任务（`FileSendTask` 持有 `shared_ptr<ScopedFd>`）；`Channel::Tie(shared_from_this())`；私有构造 + `Create()` 工厂（`include/mgkl/net/tcp_connection.h:24-…`）。
  - `Connector`：非阻塞 `connect` + `EPOLLOUT/SO_ERROR` 判定 + 30s 看门狗 + 500ms 定时重试；`host:port` 形式由独立线程 `getaddrinfo` 解析，结果通过 `weak_ptr + Poster + resolve_generation_` 安全回投 loop；`Stop()` 可从任意线程调用（实际收口排队到 loop 线程）。
  - `TcpClient`：组合 `Connector` + 当前连接；`EnableRetry` 在连接关闭后 `Restart()`；析构时停 connector 并销毁连接。
- **交互模式**：连接 ID 名称 `name-ip:port#seq`；Server 侧 `RemoveConnection` 由 IO loop 回投 base loop，再切回 IO loop `ConnectDestroyed`。Client 侧 `RemoveConnection` 同样 `RunInLoop` 串行化。
- **重构关注**：
  - `TcpConnection` 是事实上的“多发小类”：连接状态、读写缓冲、背压、sendfile、文件 fd 生命周期都在一个类中（`include/mgkl/net/tcp_connection.h` 已 156 行，实现 394 行）。
  - `HandleRead` 对 `n < 0` 一律走 `HandleError → HandleClose`（`src/net/tcp_connection.cc:213-233`），未像写路径那样区分 `IsRetryableErrno`（EAGAIN/EINTR），可重试错误会误关连接。
  - `SendFile` 与普通输出缓冲共用 `channel_->IsWriting()` 状态，仅支持一个 `pending_file_send_` 槽位。
  - `Acceptor::Listenning()`、`Socket::SetResuePort()` 拼写遗留（`include/mgkl/net/acceptor.h:31`, `include/mgkl/base/socket.h:65`）。
  - `TcpServer` 析构/连接表清理依赖 base loop 线程契约；`TcpConnection` 的 `friend class TcpServer/TcpClient` 已非必需（构造私有但工厂公开）。

### 4.5 协议编解码：`Codec` / `LengthPrefixedCodec` / `HttpCodec`

- **职责**：把字节缓冲解出消息并回调、或把 `CodecMessage` 编码为字节串。
- **接口**：`CodecStatus {kOk,kInvalidData,kMessageTooLarge,kUnsupported}`；`Decode(Buffer&, Timestamp, MessageCallback)` 在消费完整消息时逐条回调，半包返回 `kOk`；`Encode` 返回 `std::optional<std::string>`（`include/mgkl/codec/codec.h`）。
- **实现**：
  - `LengthPrefixedCodec`：13 字节大端头 `magic "MGKL"(4) | version(1) | msgId(4) | length(4)`，payload 上限 16 MiB（`include/mgkl/codec/length_prefixed_codec.h`）。
  - `HttpCodec`：复用 `HttpRequestParser::ParseFrame` 切出完整原始请求帧，仅作为 Codec 适配器；`HttpServer` 自身并不走 Codec，而是直接使用 `HttpRequestParser`。
- **架构问题**：`Codec` 是路线图宣称的“游戏与 HTTP 共享的协议层”，但生产中除 `example/test_server.cc` 和测试外没有连接/会话管线使用它；`HttpServer` 绕开 `Codec` / `HttpCodec`。`Codec` 目前是“可选示例接口”而非框架主路径（见第 17 节 P4）。

### 4.6 HTTP 栈：`HttpRequestParser` / `HttpRequest` / `HttpResponse` / `HttpSession` / `HttpTransport` / `HttpServer`

- **职责**：
  - `HttpRequestParser`（每连接实例，当前无状态）：唯一消息边界与 `Content-Length` 策略；`kNeedMore/kOk/kBadRequest/kHeadersTooLarge/kBodyTooLarge/kUnsupported`；上限头 16 KiB、体 4 MiB、拒绝 `Transfer-Encoding`。
  - `HttpRequest`：解析 request line、header（名小写）、body，推导 keep-alive（1.0/1.1 规则），拒绝不一致重复 Content-Length。
  - `HttpResponse`：`ToString()` 自动补 `Date`、`Content-Length`，`close_connection_` 时补 `Connection: close`。
  - `HttpSession`（`include/mgkl/http/http_session.h:18`）：`GetLoop/Name/SetMessageCallback/SetCloseCallback/Send/Shutdown/ForceClose` 的传输无关会话句柄。
  - `HttpTransport`（`include/mgkl/http/http_transport.h:14`）：`SetSessionCallback/SetThreadNum/Start/ListenAddress`，负责把每连接包装为 `HttpSession`。
  - `HttpServer`（`include/mgkl/http/http_server.h:25`）：每连接 `SessionState`（定义在 `src/http/http_server.cc`），负责解析循环、handler 路由、pipelining 顺序响应、keep-alive 空闲定时器（`RunAfter` 挂在连接所属 loop）、协议错误响应（400/413/431）、原子统计 `Stats`。
- **交互模式**：`HttpServer(loop, listen_addr, name)` 内部构造 `TcpServerTransport`；`HttpServer(loop, unique_ptr<HttpTransport>)` 供 TLS/自定义传输注入。`SessionState::OnMessage` 循环 `parser_.Parse` 直到 `kNeedMore`；`Send` 失败或 `Connection: close`/keep-alive 超时则 `Shutdown`/`ForceClose`。
- **架构问题**：
  - **双解析**：`HttpRequestParser::ParseFrame` 已解析 Content-Length，随后 `HttpRequest::Parse(raw)` 再次完整解析 request line/headers/body（`src/http/http_request_parser.cc`, `src/http/http_request.cc`）；两处各有 `Lower/Trim/ParseContentLength` 重复实现，后续加 chunked 或校验规则时易不一致。
  - **传输适配内联**：`PlainSession`、`TcpServerTransport` 定义在 `src/http/http_server.cc` 的匿名命名空间内，HTTP 实现文件直接依赖 `TcpServer`/`TcpConnection`；`TlsServerTransport` 在 `tls/src/https_server.cc` 复制了几乎相同的 `sessions_ + mutex_` 映射逻辑。
  - **TLS 侧导出符号**：`tls/src/https_server.cc:104` 的 `MakeTlsTransport` 位于 `namespace mgkl` 且无头文件声明，属于意外导出符号。
  - `HttpServer` 只有单一 `Handler`，无路由表/中间件/每路由指标；`Stats` 为全局聚合（无按路由/状态码/字节维度）。
  - `HttpServer` 继承被 `HttpsServer` 复用，`HttpsServer` 是“只会构造 transport 的空子类”；可考虑工厂函数 `MakeHttpsServer` 或 `HttpServer` + `TlsTransport` 组合。
  - 空闲定时器依赖 `HttpSession::GetLoop()` 的 `RunAfter`；每请求重置定时器会重新分配时间轮条目（`entries_` 分配/惰性删除），高 QPS 下需关注分配开销（当前 wrk 数据 ~40k req/s 可接受）。

### 4.7 TLS 适配层：`TlsContext` / `TlsSession` / `TlsServerTransport` / `HttpsServer`

- **职责**：`TlsContext` 管理 `SSL_CTX`（TLS ≥1.2、`SSL_OP_NO_COMPRESSION`、服务端优先级、自签证书生成）；`TlsSession` 在 `TcpConnection` 上以 memory BIO 完成握手/解密/加密并实现 `HttpSession`；`TlsServerTransport` 把 `TcpConnection` 连接事件映射为 `TlsSession` 生命周期并用互斥锁保护 `sessions_`；`HttpsServer` 构造带 TLS transport 的 `HttpServer`。
- **内部结构**：`TlsSession` 持有 `TcpConnectionPtr conn_`、`SSL*`、`plaintext_ Buffer`、`pending_write_`（上限 4 MiB）、`handshake_done_/failed_/shutdown_sent_`；`OnRaw` 把原始字节写入 rbio，`Pump` 驱动 `SSL_do_handshake`/`SSL_read` 并回调上层，`WritePlaintext`/`FlushCiphertext` 走出站；`Start()` 通过 `weak_ptr` 接管 `conn->SetMessageCallback`。
- **交互模式**：所有操作在连接所属 loop 线程；`TlsServerTransport::OnConnection` 在连接建/关时加锁增删 `sessions_[conn.get()]`，close 时 `NotifyClosed()` 转发给 `HttpServer` 的 `SessionState::OnClose`。
- **架构问题**：
  - `TlsSession::Send` 在握手未完成或 `SSL_ERROR_WANT_READ` 时把明文放进自己的 `pending_write_`，而 `FlushCiphertext` 调用的 `conn_->Send(ciphertext)` 又可能进入 `TcpConnection` 的输出缓冲/背压体系——存在**两级缓冲**，背压语义不透明：`TcpConnection` 高水位只会暂停读，不会通知 `TlsSession` 停止 `SSL_write`/`pending_write_` 增长（`pending_write_` 4 MiB 上限仅防无界）。
  - `TlsSession` 使用 `shared_from_this`（`enable_shared_from_this`），但连接句柄由 `sessions_` map 和 `HttpServer::SessionState` 持有，生命周期跨两层；关闭回调链（`NotifyClosed → close_callback_ → SessionState::OnClose`）与 `TlsSession` 析构顺序需谨慎维持。
  - `TlsServerTransport` 与 `TcpServerTransport` 的连接→会话注册表、锁、关闭流程重复；可抽公共 `SessionRegistry`/`TcpSessionTransport<SessionT>` 模板或组合。
  - 无 TLS 客户端、无 ALPN/HTTP2（路线图明确 out of scope，文档化即可）。

### 4.8 UDP / 可靠数据报：`DgramEndpoint` / `DgramServer` / `DgramClient` / `ArqSession`

- **职责**：`DgramEndpoint` 管理非阻塞 UDP socket、`recvfrom` 循环（单次 64 KiB 栈缓冲）、`SendTo`；`DgramServer`/`DgramClient` 仅构造时绑定/启动；`ArqSession` 在 `DgramEndpoint` 上实现单 peer 可靠消息：
  - 24 字节大端头：`magic "AR"(2) | version(1) | flags(1) | seq(4) | ack(4) | sack(4) | msgId(4) | frag_index(2) | frag_count(2)`。
  - 32 包滑动窗口、累积 ACK + 32 位 SACK、200ms RTO 指数退避至 2s、3 个后续包到达触发快速重传（每个 hole 一次）、1200 字节分片、消息级有序重组、单 peer 学习（只允许 DATA 学习 peer）、8 MiB 消息上限、8192 队列上限。
- **交互模式**：`ArqSession` 在构造时创建并启动内部 `DgramEndpoint`；`Connect(peer)` 显式设目的地址（服务端可由首个 DATA 学习）；发送直接入 `send_queue_` 并 `PumpSend()` 按窗口发包；ACK/RTO 由 `EventLoop` 定时器驱动；回调 `MessageCallback(const std::string&)` 仅交付完整消息。
- **架构问题**：
  - `ArqSession` 单类承担帧编解码、发送窗口、重传定时器、接收缓存、重组、统计（实现 455 行），内部私有函数与常量难以单独复用/配置；建议拆 `ArqWire`（编解码，纯函数）、`ArqSender`、`ArqReceiver` 或至少把常量/参数结构体化。
  - 协议不做拥塞控制/FEC/流模式/seq 回绕处理，属于路线图明确 toy 定位，重构时不要扩大协议范围。
  - `DgramEndpoint::SendTo` 对短写按失败返回但不会重试（UDP 短写几乎不发生，保持现状即可）。
  - `ArqSession` 无独立测试用 fake clock，测试依赖真实 RTO/丢包中继（`test/arq_test.cc`）。

### 4.9 日志与观测：`Logger` / `AsyncLogging` / `LogFile`

- **职责**：`LOG_INFO/ERROR/FATAL/DEBUG` 宏格式化到 1024 字节日志行（带级别、时间、pid、tid）→ `Logger::Instance()` 或独立 `Logger` → 可插拔 `Sink(line,len,immediate)`；`AsyncLogging` 用前端缓冲（阈值 64 KiB，初始预留 4 KiB）+ 后端线程 + 双缓冲队列（`max_pending_buffers` 上限、超时 3s、`Flush(bool sync)` 同步等待、`EnableDailyRoll(loop)` 挂 `RunDailyAt(0,0,0)` 调 `LogFile::Roll`）；`LogFile` 按 256MB 滚动 + 按天外部滚动，文件名 `basename.YYYYMMDD-HHMMSS[.seq].log`。
- **交互模式**：默认 `Logger` 同步写 stdout；FATAL 始终同步写 stderr 后 `abort()`；通过 `Logger::Instance().SetSink(...)` 接入 `AsyncLogging::Append`（宏使用全局 Instance，测试可构造独立 `Logger` 验证阈值/自定义 sink）。
- **架构问题**：
  - **热路径同步日志**：`EPollPoller::Poll`、`EPollPoller::UpdateChannel/RemoveChannel`、`Channel::HandleEventWithGuard` 都调用 `LOG_INFO`（`src/reactor/epoll_poller.cc:41,50,82,114`, `src/reactor/channel.cc:43`），每事件/每 poll 都走 `Logger::Log` 加锁、格式化时间；即使用户接入异步 sink，仍付出 `std::string` 构造与 `sink_mutex_` 开销。重构应把高频日志降级为 `DEBUG`/编译期开关或引入分级 trace 宏。
  - 宏使用固定 1024 字节 `snprintf`，超长截断；无日志上下文（连接名、请求 ID）传播机制。
  - `AsyncLogging` 生命周期/锁协议复杂（3 个 condition_variable、generation 计数、`stopped_` 直写），`EnableDailyRoll` 要求 loop 线程且在 loop 生命周期内析构；建议抽 `AsyncLogSink` 明确与 `EventLoop` 的绑定关系并补 TSan 覆盖。
  - `Logger` 全局单例与宏使组件无法自然注入 logger/tag；可在重构中引入 `LogSink`/`Logger*` 默认回退全局。
  - `LogFile::Append` 的 `written_bytes_` 为 `int`，256MB 阈值在 32 位环境有溢出风险（Linux 64-bit int 仍为 32 位，`max_bytes_` 默认 268,435,456 < INT_MAX 安全，但可配置更大值时不安全）。

### 4.10 信号与优雅退出：`SignalSource`

- **职责**：构造时 `pthread_sigmask(SIG_BLOCK)` 屏蔽指定信号并保存旧掩码，创建 `signalfd`（非阻塞、CLOEXEC）挂到 loop 的 `Channel`；析构时恢复原掩码。
- **约束**：必须在创建其它线程前安装（子线程继承信号掩码，否则信号可能落在未屏蔽线程导致默认动作）；构造/析构须在 loop 线程。
- **重构观察**：当前失败路径用 `LOG_FATAL`（进程退出），与“启动期可返回 `Status`”趋势略不一致；旧掩码恢复逻辑已有测试（`test/signal_test.cc`）。

### 4.11 基础组件：`Buffer` / `AnyAddress` / `Socket` / `ScopedFd` / `Status` / `Timestamp`

- `Buffer`：`reader_index_/writer_index_` + `kCheapPrepend=8`、`kInitialSize=1024`；`ReadFd` 用 `readv` 两段（buffer 可写区 + 64 KiB 栈 extrabuf）避免多次系统调用；`WriteFd` 使用 `send(MSG_NOSIGNAL)`；无显式容量上限（由上层协议/调用方约束）。
- `AnyAddress`：`sockaddr_storage` 封装 IPv4/IPv6；`ToIpPort` 输出 `[::1]:port`；非法 IP 记录错误并回退 `127.0.0.1` 且 `IsValid()==false`（构造期不抛错）。
- `Socket`：TCP socket RAII（析构 close）；`ScopedFd` 是通用 fd 守卫，定义在 `include/mgkl/base/socket.h` 中用于 `SendFile` 任务。
- `Status`：`ErrorCode` 枚举 + 系统 `errno` 的组合返回类型；`CodecStatus` 是独立的协议状态枚举（两者未统一）。
- `Timestamp`：`gettimeofday` 微秒时间戳；`ToString` 用 `localtime_r`。

---

## 5. 架构分层与依赖规则

### 5.1 逻辑层与允许的依赖方向

| 层 | 代表文件 | 可以依赖 | 禁止依赖 |
| --- | --- | --- | --- |
| L0 基础 | `include/mgkl/base/*.h`（buffer/any_address/socket/status/timestamp/current_thread/non_copyable/thread）, `include/mgkl/log/logger.h` | 仅标准库 / POSIX | 任何 Reactor/TCP/协议头 |
| L1 Reactor/运行时 | `include/mgkl/reactor/*.h`（event_loop/channel/poller/epoll_poller/time_wheel/wall_clock/signal_source/event_loop_thread*/event_loop_thread_pool） | L0 | L2+（当前 `reactor/channel.h` 前置声明 `EPollPoller` 是例外） |
| L2 传输 | `include/mgkl/net/*.h`（acceptor/tcp_*/connector/callbacks/dgram_*/arq_session） | L1, L0 | HTTP/TLS/ARQ |
| L3 协议/会话 | `include/mgkl/codec/*.h`, `include/mgkl/http/*.h` | L2(仅抽象/适配所需), L1, L0 | TLS/OpenSSL |
| L4 TLS 适配 | `tls/include/mgkl/tls/*.h`, `tls/src/*` | L3 `HttpSession`/`HttpTransport`, L2, L1, L0, OpenSSL | 无 |
| L5 应用 | `example/`, `test/`, `bench/` | 任意公开头 | 无 |

### 5.2 已存在的依赖违规/坏味道（按重构优先级）

| 编号 | 位置 | 问题 | 影响 | 建议 |
| --- | --- | --- | --- | --- |
| D1 | `include/mgkl/reactor/channel.h:90` | `Channel` friend `EPollPoller` 与 `Poller`；`index_` 语义绑定 epoll 注册计数 | Poller 抽象向后端泄漏；新增后端需改 Channel | 把注册簿记移到 Poller 内部（`unordered_map<Channel*, State>`）或只 friend 基类 `Poller` |
| D2 | `src/http/http_server.cc` | HTTP 实现文件直接包含 `include/mgkl/net/tcp_server.h`/`include/mgkl/net/tcp_connection.h` 实现明文 transport | 协议层与传输层实现耦合，无法单独复用 | 拆出 `src/net/tcp_transport.cc` / 公共 `SessionRegistry` |
| D3 | `tls/src/https_server.cc:104` | `MakeTlsTransport` 无声明且外部链接 | 符号泄漏，潜在 ODR/命名冲突 | 放入匿名命名空间或 `detail` 头 |
| D4 | `include/mgkl/net/tcp_server.h` | 头文件包含 `include/mgkl/net/acceptor.h`/`include/mgkl/reactor/channel.h`/`include/mgkl/base/buffer.h`/`include/mgkl/reactor/event_loop.h`/`include/mgkl/net/tcp_connection.h` | 编译期耦合大、消费者被迫加载整套依赖 | 前置声明 + PIMPL（或 `unique_ptr<Impl>`） |
| D5（已解决） | `include/mgkl/net/connector.h` | 原先包含 `socket.h` 但未使用；目录重组时已移除 | 冗余依赖 | — |
| D6 | `include/mgkl/reactor/wall_clock.h` | `detail::Next*DelayUs` 实现细节暴露在公共头 | API 表面膨胀 | 移到 `src/reactor/wall_clock.cc` 或 `include/mgkl/detail/` 私有头 |
| D7 | `include/mgkl/base/socket.h` | `ScopedFd` 与 `Socket` 混放 | 通用工具污染 socket 头 | 拆 `include/mgkl/base/scoped_fd.h` |
| D8 | 全局 | `Acceptor::Listenning`、`Socket::SetResuePort` 拼写错误 | 公共 API 拼写债 | 重构阶段改名并保留 `[[deprecated]]` 别名（本仓库无外部消费者，可直接改） |
| D9（已解决） | `tls/include/mgkl/tls/{https_server,tls_context}.h` | 原先 `mgkl_tls` 的两个公开头混放在 core 的 `include/` 根目录；目录重组后迁到 `tls/include/mgkl/tls/`，`tls_session.*` 收进 `tls/src/` | 目标归属清晰，core-only 消费者不再看到 OpenSSL 头 | — |

### 5.3 依赖注入与可测试接缝

| 接缝 | 定义 | 使用者 |
| --- | --- | --- |
| `EventLoop(PollerFactory)` | 注入任意 `Poller`（测试用 `FakePoller`） | `test/event_loop_test.cc` |
| `EventLoop(PollerFactory, shared_ptr<WallClock>)` | 注入墙钟（`SystemWallClock` 默认） | 墙钟/定时器测试可注入假时钟 |
| `Logger::SetSink` / 独立 `Logger` | 日志落点/阈值注入 | 日志测试、AsyncLogging 接线 |
| `HttpServer(loop, unique_ptr<HttpTransport>)` | 传输层注入（明文/TLS/自定义） | `HttpsServer`、`test/tls_test.cc` |
| `HttpSession` | 会话抽象，可替换底层 transport | TLS、自定义内存会话 |
| `TcpServer::SetThreadInitCallback` / `EventLoopThread` 构造回调 | loop 初始化扩展 | 应用自定义线程本地状态 |
| 回调 setter（`SetMessageCallback` 等） | 应用逻辑组合点 | 所有示例/测试 |

---

## 6. 数据架构

### 6.1 缓冲与字节序

- `Buffer` 采用 `| prependable | readable | writable |` 三区布局，读用 `Retrieve/RetrieveAsString`，写用 `Append/EnsureWritableBytes`，socket 读用 `ReadFd`（`readv`），socket 写用 `WriteFd`（`send(MSG_NOSIGNAL)`）。
- 协议字节序：`LengthPrefixedCodec` 与 `ArqSession` 均为**大端网络序**（`Store16/Store32` 内部用 `htons/htonl` 再 memcpy；读取时 `ntohs/ntohl`）。
- `HttpResponse` header 存储用小写 key 的 `std::map`（有序输出），自动补 `date`/`content-length`/`connection`。

### 6.2 线缆格式

**LengthPrefixedCodec（13 字节头）**

| 偏移 | 字段 | 宽度 | 说明 |
| --- | --- | --- | --- |
| 0 | magic | 4 | `0x4D474B4C` ("MGKL") |
| 4 | version | 1 | `0x01` |
| 5 | msgId | 4 | 应用消息类型 |
| 9 | length | 4 | payload 长度，≤ 16 MiB |
| 13 | payload | length | 原始字节 |

**ARQ（24 字节头，UDP）**

| 偏移 | 字段 | 宽度 | 说明 |
| --- | --- | --- | --- |
| 0 | magic | 2 | `0x4152` ("AR") |
| 2 | version | 1 | `0x01` |
| 3 | flags | 1 | bit0 DATA, bit1 ACK |
| 4 | seq | 4 | 包序号（从 1 递增） |
| 8 | ack | 4 | 累积确认号（接收端 `expected_seq_`） |
| 12 | sack | 4 | 32 位 SACK 位图（基于 ack 的后续 32 个序号） |
| 16 | msgId | 4 | 消息 ID（分片重组键） |
| 20 | frag_index | 2 | 分片下标 |
| 22 | frag_count | 2 | 分片总数 |
| 24 | payload | ≤1200 | DATA 载荷 |

**HTTP/1.x（Content-Length 模式）**

- 起始行 + header + `\r\n\r\n` + body；`HttpRequestParser::ParseFrame` 基于 `\r\n\r\n` 搜索头部结束，读 `Content-Length` 后切帧；`Transfer-Encoding` 直接 `kUnsupported`；重复且不一致的 Content-Length 视为 `kBadRequest`。
- 限制：header ≤ 16 KiB，body ≤ 4 MiB，超限映射为 431/413。

### 6.3 状态机

**TcpConnection**（`include/mgkl/net/tcp_connection.h`）

```mermaid
stateDiagram-v2
    [*] --> kConnecting: Create() (TcpServer/TcpClient)
    kConnecting --> kConnected: ConnectEstablished()
    kConnected --> kDisconnecting: Shutdown()/ForceClose()
    kConnected --> kDisconnected: HandleClose()/HandleError()
    kDisconnecting --> kDisconnected: ShutdownInLoop 收到 FIN / ForceCloseInLoop / ConnectDestroyed()
    kDisconnected --> [*]: 析构 (assert kDisconnected)
```

**Connector**（`include/mgkl/net/connector.h`）

```text
kDisconnected --Start/StartInLoop/Retry--> kConnecting
kConnecting --HandleWrite(err==0)--> kConnected
kConnecting --HandleWrite(err!=0)/HandleError/FailConnect/timeout--> kDisconnected --Retry 0.5s--> kConnecting
任意 --Stop()--> (loop 线程 StopInLoop 取消看门狗/关闭在途 fd) / Restart() 递增 resolve_generation_ 重来
```

**TlsSession 标志组合**：`failed_`（失败即 `ForceClose` 底层连接）、`handshake_done_`（握手前发送进入 `pending_write_`）、`shutdown_sent_`（只发一次 `SSL_shutdown`）。

**HttpServer::SessionState**：`closed_` 与 `close_after_reply_` 两个布尔标志驱动 `OnMessage` 循环；idle timer 每次请求重新武装；`Send` 失败/请求非 keep-alive/响应要求 close/协议错误 → 关闭。

**ArqSession**：发送侧 `next_seq_/last_ack_/fast_retransmit_seq_/rto_ms_/send_queue_/in_flight_`；接收侧 `expected_seq_/recv_buffer_/reassembly_active_/reassembly_`；`rto_timer_id_` 每次累积 ACK 前移重武装，重复 ACK 不推迟超时。

### 6.4 所有权与生命周期

| 对象 | 拥有者 | 生命周期要点 |
| --- | --- | --- |
| `Poller` / `TimeWheel` / `WallClock` / `Poster` | `EventLoop` | loop 线程独占；`Poster` 用互斥锁保护 `alive_` 供跨线程安全投递 |
| `Channel` | Acceptor / TcpConnection / Connector / HttpServer 等 | 构造在 loop 线程，注册/注销在 loop 线程；析构前 `DisableAll()`+`Remove()`；`Tie()` 防止回调中销毁 |
| `TcpConnectionPtr` | `TcpServer::connections_` 或 `TcpClient::conn_ptr_` + 回调/任务捕获 | `shared_from_this` 跨线程保活；关闭后必须走 `ConnectDestroyed` |
| `HttpSessionPtr` | `SessionState::session_`（weak）+ transport 的 `sessions_`（shared）+ 连接回调 | `SessionState` 通过 `self_` weak 防循环；close 后 `session_.reset()` |
| `HttpTransport` | `HttpServer::transport_` | 构造注入，随 server 析构 |
| `TlsContext` | `shared_ptr`（示例/HttpsServer） | `SSL_CTX` 多 `SSL` 共享，需活过所有 `TlsSession` |
| `SSL*` / BIO | `TlsSession` | `SSL_set_bio` 接管所有权，析构 `SSL_free` |
| `Connector` | `TcpClient::connector_`（shared）+ 重试定时器/解析回调 `weak_ptr` | 析构时 `Stop()` 清理在途 fd/定时器 |
| `AsyncLogging` | 应用 | `Start` 一次；`Stop/Flush` 同步；`EnableDailyRoll` 与 loop 生命周期绑定（析构前取消） |
| `FileSendTask` | `TcpConnection::pending_file_send_` | `shared_ptr<ScopedFd>` 保证发送完成或放弃即 close fd |
| `DgramEndpoint` | `DgramServer/DgramClient/ArqSession` | fd RAII 于析构 close；`ArqSession` 析构先取消 RTO 定时器 |

---

## 7. 横切关注点实现

### 7.1 错误处理与韧性

| 机制 | 适用场景 | 语义 |
| --- | --- | --- |
| `Status` + `Ok()/Error()` | 启动/绑定/监听/初始化（`Acceptor::Listen`, `TcpServer::Start`, `HttpServer::Start`, `EventLoop::Error`, `TlsContext::Error`） | 不靠异常；可携带 `ErrorCode` 与 errno |
| `CodecStatus` | 协议解码（`Codec::Decode`） | 区分非法数据/过大/不支持 |
| `HttpRequestParser::Status` | HTTP 解析 | 映射到 400/413/431 响应并可统计 |
| `bool` 返回 | `Send`/`SendTo`/`SendFile` 接受性、`Connect` 等 | 发送路径表示是否接受/运行中失败；部分调用点未区分“排队成功”与“已写出” |
| `LOG_FATAL` + `abort` | 线程亲和性违规、致命初始化失败（如 signalfd 创建失败）、空 loop 参数 | release 仍生效 |
| `assert()` | 状态不变式（析构时 `state_==kDisconnected`、时间轮桶到期等） | debug 有效 |
| 回调错误传播 | 连接错误 → `HandleError`/`HandleClose` → connection/close callback | 不发异常 |
| 重试/看门狗 | `Connector` 定时重试（500ms）、30s 连接超时、DNS 失败重试；`ArqSession` RTO 退避 | 仅连接建立阶段；数据发送失败即关闭 |
| 背压 | `TcpConnection` 高水位默认 64 MiB：暂停读事件；`AsyncLogging` 队列满丢缓冲并计 `DroppedBytes` | 写路径背压不反馈给上层 API |

**重构点**：`Status` 与 `CodecStatus`、`HttpRequestParser::Status` 可共享错误域/映射函数；`TcpConnection::HandleRead` 可重试 errno 误判（详见 4.4）；`Connector::Retry` 的 0.5s/30s 常量可配置化；`HttpServer` 对 `handler` 抛异常无保护（框架定位推荐 noexcept handler 并在文档声明）。

### 7.2 日志与可观测性

- 级别：`kDebug(0) < kInfo < kError < kFatal`；默认阈值 `kInfo`；`MUDEBUG` 控制 `LOG_DEBUG` 宏是否存在（编译期裁剪）。
- 输出格式：`[LEVEL]YYYY/MM/DD HH:MM:SS [pid:tid] msg`（`Logger::Log`）。
- 观测数据：`HttpServer::Stats`（requests/protocol_errors/idle_closes/send_failures/closed_sessions）、`ArqSession::Stats`（发送/接收/重传/快重传/RTO/无效分片/丢弃）、`AsyncLogging::DroppedBytes()`；无集中 metrics/健康检查/trace id。
- 热路径日志：`EPollPoller` / `Channel` 的 `LOG_INFO` 为默认开启（阈值 kInfo），生产会非常吵且慢（见 4.9）。

### 7.3 输入校验与安全

- HTTP：头/体大小限制、拒绝 `Transfer-Encoding`（不走 chunked）、重复 Content-Length 一致性校验、请求行/版本基本校验；无 URL 解码/路径规范化、无 header 数量上限（受 16KiB 总长约束）、无鉴权/授权模型、无 TLS 客户端校验（服务端 only）。
- TLS：TLS ≥ 1.2、禁用压缩、服务端加密套件优先；服务端证书/私钥加载失败返回 `bool`；`TlsSession` 加密前明文缓冲上限 4 MiB。
- ARQ：magic/version/flags 校验、分片数/索引/payload 上限、仅 DATA 可学习 peer、单 peer 地址绑定、消息/队列上限；不防重放/不加密。
- 地址：`AnyAddress` 非法 IP 回退 loopback 并置 `valid_=false`（不抛错）；`Connector` 解析 `host:port` 失败会记录并保持 invalid。
- 进程：`TcpServer::Start` 用 `std::call_once` 设置 `SIGPIPE=SIG_IGN` 兜底 `sendfile(2)`；其余写路径 `MSG_NOSIGNAL`；`SignalSource` 用 signalfd 化信号为事件。

### 7.4 配置管理

当前无集中配置系统：超时/阈值/上限以**编译期常量**或构造参数/少量 setter 存在：

| 配置项 | 位置 | 默认值 | 可配置性 |
| --- | --- | --- | --- |
| `kPollTimeMs` | `src/reactor/event_loop.cc` | 10000 ms | 否 |
| tick / 层数 / 槽数 | `include/mgkl/reactor/time_wheel.h` | 100ms / 3 / 64 | 否（编译期） |
| 连接超时 / 重试间隔 | `include/mgkl/net/connector.h` / `src/net/connector.cc` | 30s / 0.5s | 否 |
| 高水位 | `include/mgkl/net/tcp_connection.h` | 64 MiB | `SetHighWaterMarkCallback` 同时设阈值 |
| HTTP 超时 | `HttpServer::SetKeepAliveTimeout` | 60s | 是 |
| HTTP 头/体上限 | `include/mgkl/http/http_request_parser.h` | 16 KiB / 4 MiB | 否 |
| 帧/消息/队列上限 | `include/mgkl/codec/length_prefixed_codec.h` / `src/net/arq_session.cc` | 16 MiB / 8 MiB / 8192 | 否 |
| 日志阈值/滚动 | `Logger`, `LogFile`, `AsyncLogging` | kInfo / 256 MB | 构造/SetLevel/SetSink |
| 路径/端口/线程数 | 示例/调用方 | 8080/8443 等 | 构造/SetThreadNum |

重构方向：引入不可变配置结构体（如 `ServerOptions`/`ConnectorOptions`/`HttpLimits`），保持默认值不变、支持测试注入。

### 7.5 认证授权

框架不提供认证/授权，示例与 handler 自行处理。TLS 仅为传输加密（服务端单向认证，自签证书生成用于 demo/测试）。重构不应把业务鉴权塞入框架核心，可在 HTTP 层示例/扩展点中提供中间件约定。

---

## 8. 服务通信模式

| 通道 | 协议/格式 | 传输 | 语义 | 背压/限流 |
| --- | --- | --- | --- | --- |
| `TcpServer`/`TcpClient` 原生字节流 | 无（由使用方 `Codec` 解释） | TCP | 有序可靠字节流，回调按连接串行 | 高水位暂停读；输出缓冲无硬上限 |
| `LengthPrefixedCodec`（游戏 demo） | 13B 头 + payload | TCP | 帧有界（16MiB） | 上层应用控制 |
| HTTP/1.1 (`HttpServer`) | Content-Length + keep-alive + pipelining | TCP 或 TLS | 请求-响应顺序保持；pipelining 按序回复 | 请求体 4MiB；空闲连接定时回收 |
| TLS (`HttpsServer`) | TLS 1.2/1.3, memory BIO | TCP | 在 `HttpSession` 上加密透明 | `pending_write_` 4MiB；不向 TLS 层传递 TCP 背压 |
| UDP (`DgramEndpoint`) | 原始 datagram | UDP | 不可靠、有界 64KiB 接收缓冲 | 无 |
| ARQ (`ArqSession`) | 24B 头 + 1200B 分片 | UDP | 单 peer 可靠有序消息、窗口 32、RTO 重传 | 窗口、队列 8192、消息 8MiB |

通信实现特点：

- **同步/异步**：全部异步回调驱动；无阻塞调用（只有 `getaddrinfo` 被移到独立线程、`AsyncLogging::Flush` 是显式同步等待）。
- **回调注册**：`SetConnectionCallback/SetMessageCallback/SetWriteCompleteCallback/SetCloseCallback/SetHighWaterMarkCallback`（`include/mgkl/net/callbacks.h`）；类型别名集中在 `include/mgkl/net/callbacks.h`。
- **API 版本化**：无协议版本协商/API 版本管理；`LengthPrefixedCodec`/ARQ 头含 version 字段但当前只接受 1。
- **服务发现**：无；`TcpClient`/`Connector` 接收静态地址或 `host:port` 做一次性 DNS 解析。
- **重试语义**：仅连接阶段（Connector）；请求级重试由业务/HTTP 客户端负责；ARQ 为传输级自动重传。

---

## 9. 技术专项架构模式（C++17 / Linux）

- **RAII**：`Socket`、`ScopedFd`、`unique_ptr<Channel>`、`shared_ptr<TlsContext>`、`ScopedFd` in `FileSendTask`、`unique_ptr<Entry>` in TimeWheel。
- **不可拷贝**：`NonCopyable` 基类（`include/mgkl/base/non_copyable.h`）用于所有资源/线程对象；移动语义仅在有意的任务结构（`FileSendTask`/`Packet`）中使用。
- **删除隐式回调捕获问题**：跨线程 lambda 显式捕获 `shared_from_this()`；`Channel::Tie(shared_ptr)` + `weak_ptr` 保护事件分发期间对象生命周期。
- **C++17 特性**：`std::optional`（`Codec::Encode`、`FileSendTask`）、`std::string_view` 未使用（多用 const std::string&）、结构化绑定少量、`if constexpr` 未用、`[[maybe_unused]]` 有使用。
- **编译期告警**：`-Wall -Wextra -Werror` 默认（`ENABLE_WERROR=ON`）；sanitizer 互斥。
- **Linux 系统调用封装**：非阻塞 socket 统一 `SOCK_NONBLOCK|SOCK_CLOEXEC`；`accept4`；`signalfd`；`timerfd`（`CLOCK_MONOTONIC`）；`eventfd(EFD_NONBLOCK|EFD_CLOEXEC)`；`MSG_NOSIGNAL`；`sendfile`。
- **无异常设计**：API 不抛异常；错误通过 `Status`/bool/回调状态表达；构造失败可延后由 `Ok()/Error()` 检查。
- **CMake 模式**：`add_subdirectory` 消费（无 install/export，明确 out of scope）；`mgkl_core`、`mgkl_tls` 为 SHARED；bench 独立 target；KCP 以 `-w` 抑制告警；`src/CMakeLists.txt` 与 `tls/CMakeLists.txt` 已改为显式源列表（无 GLOB）；include 根为 `include/`，TLS 额外暴露 `tls/include/`、私有 `tls/src/`。

---

## 10. 实现模式

### 10.1 接口设计模式

- **抽象基类 + 工厂默认实现**：`Poller::NewDefaultPoller`（Linux 仅 `EPollPoller`），测试可注入 `FakePoller`。
- **窄接口 + 回调注入**：`HttpSession`/`HttpTransport` 仅暴露生命周期 + 消息/关闭回调 + 发送/关闭动作；`HttpServer` 不感知连接细节。
- **模板方法/状态分发**：`Channel::HandleEvent` → `HandleEventWithGuard` 固定顺序（close → error → read → write）。
- **接口与数据分离**：`Codec` 只操作 `Buffer&` + `CodecMessage`，不持有连接；`LengthPrefixedCodec` 无状态。
- **配置注入**：`EventLoop` 构造器接受 `PollerFactory` 与 `shared_ptr<WallClock>`；`Logger` 支持实例级阈值与 sink。

### 10.2 跨线程任务编组模式（核心惯用法）

```cpp
// include/mgkl/reactor/event_loop.h — Poster 使 loop 生命周期外的线程安全投递
bool EventLoop::Poster::Post(Functor cb) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!alive_ || loop_ == nullptr) return false;
  loop_->QueueInLoop(std::move(cb));
  return true;
}

// src/net/tcp_connection.cc — 跨线程发送：复制 payload + shared_from_this 保活
bool TcpConnection::Send(const std::string& buf) {
  if (state_ != kConnected) return false;
  if (loop_->IsInLoopThread()) return SendInLoop(buf.c_str(), buf.size());
  loop_->RunInLoop([conn = shared_from_this(), msg = buf]() {
    conn->SendInLoop(msg.data(), msg.size());
  });
  return true;
}
```

### 10.3 会话适配器模式（HTTP/TLS）

```cpp
// include/mgkl/http/http_session.h — 传输无关句柄
class HttpSession : NonCopyable {
 public:
  using MessageCallback = std::function<void(Buffer&, Timestamp)>;
  using CloseCallback = std::function<void()>;
  virtual EventLoop* GetLoop() const = 0;
  virtual const std::string& Name() const = 0;
  virtual void SetMessageCallback(const MessageCallback& cb) = 0;
  virtual void SetCloseCallback(const CloseCallback& cb) = 0;
  virtual bool Send(const std::string& data) = 0;
  virtual void Shutdown() = 0;
  virtual void ForceClose() = 0;
};

// include/mgkl/http/http_transport.h — 监听/建会话抽象
class HttpTransport : NonCopyable {
 public:
  using SessionCallback = std::function<void(const HttpSessionPtr&)>;
  virtual void SetSessionCallback(const SessionCallback& cb) = 0;
  virtual void SetThreadNum(int num_threads) = 0;
  virtual Status Start() = 0;
  virtual AnyAddress ListenAddress() const = 0;
};
```

### 10.4 发送/背压模式

```cpp
// src/net/tcp_connection.cc — SendInLoop 先尝试直写，剩余入缓冲并启用 EPOLLOUT
if (!channel_->IsWriting() && output_buffer_.ReadableBytes() == 0) {
  nwrote = ::send(channel_->Fd(), data, len, MSG_NOSIGNAL);
  ...
}
if (!fault_error && remaining > 0) {
  const size_t old_len = output_buffer_.ReadableBytes();
  const bool crossed = high_water_mark_ > 0 &&
                       old_len < high_water_mark_ &&
                       old_len + remaining >= high_water_mark_;
  if (crossed && reading_) {
    reading_ = false;
    channel_->DisableReading();  // 反压到对端
  }
  if (crossed && high_water_mark_callback_)
    loop_->QueueInLoop(std::bind(high_water_mark_callback_,
                                 shared_from_this(), old_len + remaining));
  output_buffer_.Append((char*)data + nwrote, remaining);
  if (!channel_->IsWriting()) channel_->EnableWriting();
}
```

### 10.5 定时器/看门狗模式

- `TimeWheel::Schedule(delay_us, cb, next_delay)`：一次性任务用空 `NextDelay`；周期任务在回调后调用 `NextDelay()` 重算延迟（支持墙钟 DST 漂移）。
- 重复任务保留 `TimerId`，回调内可 `Cancel(id)`；取消采用惰性删除（条目到槽或溢出回收时清理）。
- 看门狗示例：`Connector` 30s `RunAfter` + 每次失败 `CancelConnectTimeout()`；`ArqSession::ArmRto()` 每次累积 ACK 前移取消并重设。

### 10.6 异步日志双缓冲模式

- 前端 `Append` 写入 64 KiB 前端缓冲；满或 `Flush` 时 `done_buffers_.push_back(move(cur_buffer_))` 并从 `spare_buffers_` 取新缓冲；后端线程 swap `done_buffers_` 批量写入 `LogFile`；缓冲用后清空回收。
- 背压：`max_pending_buffers_`（默认 64）满时丢弃当前前端缓冲并累加 `DroppedBytes()`；`Flush(sync)` 用 generation 计数等待后端完成并可选 `fsync`。

---

## 11. 测试架构

### 11.1 测试技术栈与组织

- 框架：doctest（`test/doctest.h` 内嵌）；单一可执行 `mgkl_tests` 串联 `main.cc` + 13 个测试套件文件（`test/CMakeLists.txt`），通过 `add_test(NAME unit)` 与 `unit.dryrun` 接入 ctest；`mgkl_udp_bench_smoke` 作为烟雾回归。
- 测试风格：真实 socket（loopback）+ 真实 `EventLoop`/`EventLoopThread` + 真实定时器（`test/timer_test.cc` 用 `RunAfter` 短延时 + future/条件变量有界等待）；不使用虚拟时间（路线图明确 out of scope，`WallClock` 可注入但仍以真实等待为主）。
- 代表用例分布：

| 测试文件 | 覆盖内容 |
| --- | --- |
| `buffer_test.cc` | Buffer 读写/扩容/retrieve |
| `timestamp_test.cc` | Timestamp 基本行为 |
| `address_test.cc` | `AnyAddress` IPv4/IPv6 解析与 `ToIpPort` |
| `timer_test.cc` | 时间轮排序、tick 向上取整、取消、周期自取消、级联、溢出、墙钟 `Next*DelayUs`、`EventLoop` 定时门面 |
| `event_loop_test.cc` | `FakePoller` 注入、`RunInLoop/QueueInLoop/Quit/Wakeup`、`EventLoopThread`、跨线程唤醒 |
| `codec_test.cc` | LengthPrefixed 编解码、拆包/粘包、非法 magic/version/超限 |
| `http_test.cc` | 请求解析、keep-alive、parser 边界、pipelining、空闲超时、错误响应 |
| `client_test.cc` | TcpServer+TcpClient 回环 echo、重试、DNS host:port |
| `arq_test.cc` | 窗口、分片重组、RTO、快速重传（经丢包中继） |
| `dgram_test.cc` | IPv4/IPv6 datagram echo、空报文、队列 |
| `tls_test.cc` | 自签证书 + TLS 1.2/1.3 HTTPS 请求 |
| `async_log_test.cc` | 双缓冲、无丢日志、Flush、队列满丢弃、按天滚动 |
| `signal_test.cc` | signalfd 投递、旧掩码恢复 |

### 11.2 测试边界与缺口

- **存在的缝**：`FakePoller`（EventLoop 单测）、`WallClock` 注入（墙钟纯函数）、`Logger` 可注入 sink、`HttpTransport`/`HttpSession` 可替换（但暂无 in-memory fake transport 测试）。
- **缺口**：
  - 测试目标为单一大可执行文件，模块级测试无法独立运行；重构拆分 target 后可分模块 ctest 标签。
  - `ArqSession`/`Connector`/`TlsSession` 的关键状态机主要靠集成/压力测试覆盖，缺少 fake clock + fake dgram/socket 的确定性单测。
  - 没有针对 `HandleRead` 可重试 errno、`high_water_mark_callback` 触发、`WriteFd` 非可重试错误关闭路径的定向用例（`bench/tsan_stress.sh` 与 file server fixture 间接覆盖压力路径）。
  - 没有 CI 配置（路线图明确无 CI），sanitizer 通过本地脚本/手动构建矩阵执行。

---

## 12. 部署与构建架构

### 12.1 CMake 目标拓扑

```mermaid
flowchart LR
    E1["testserver"] --> CORE
    E2["httpserver"] --> CORE
    AT["mgkl_fileserver"] --> CORE
    B1["mgkl_echo_bench"] --> CORE
    E3["httpsserver"] --> TLS["mgkl_tls (SHARED)<br/>tls/src/*.cc<br/>OpenSSL::SSL/Crypto"]
    T["mgkl_tests"] --> CORE
    T --> TLS
    B2["mgkl_udp_bench"] --> CORE
    B2 --> KCP["mgkl_kcp (STATIC, -w)"]
    TLS --> CORE["mgkl_core (SHARED)<br/>src/&lt;module&gt;/*.cc, Threads::Threads"]
```

- 无 install/export 规则；消费方式为 `add_subdirectory`/FetchContent 后链接 `mgkl::core` / `mgkl::tls`（README）。
- 构建选项：`ENABLE_ASAN`/`ENABLE_UBSAN`/`ENABLE_TSAN` 互斥（CMake 强制检查）；`ENABLE_WERROR=ON` 默认；默认构建类型 `Debug`。
- 可执行产物：`build/example/testserver`、`httpserver`、`httpsserver`、`build/bench/mgkl_echo_bench`、`mgkl_udp_bench`、`mgkl_fileserver`、`build/test/mgkl_tests`。
- 测试证据：`ctest --test-dir build` 3/3 通过（2026-12-19 本地验证），`bench/tsan_stress.sh` 为 sanitizer 压测入口；性能数据见 `bench/http_wrk_report.md`（HTTP 40,777 req/s，HTTPS 33,365 req/s；Debug build，仅参考）。
- 环境要求：Linux + CMake ≥ 3.14 + C++17 编译器 + pthread；`mgkl_tls` 构建需 OpenSSL（`find_package(OpenSSL REQUIRED)` 未写版本下限；README 定位 OpenSSL 3.x/4.x，实测 TSan/ASan/UBSan 与 TLS 1.2/1.3 由 `tls_test.cc` 覆盖）。

### 12.2 部署特征

- 进程内库形态，无容器/服务发现/配置中心/健康检查端点；示例直接绑定固定端口（8080/8443/18000 等）。
- 日志落盘路径通过 `AsyncLogging` 构造参数指定；`LogFile` 无创建目录逻辑（目录需已存在）。
- 无环境变量/配置文件读取；所有配置硬编码或调用方传入。

---

## 13. 扩展与演进模式

### 13.1 新功能落点速查

| 需求 | 落点 | 关键步骤 |
| --- | --- | --- |
| 新应用协议（自定义帧） | `include/mgkl/codec/xxx_codec.h` 新增 `XxxCodec : Codec` + `src/codec/xxx_codec.cc` | 实现 `Decode/Encode`，在连接 `MessageCallback` 中驱动；复用 `Buffer`；补充拆包/粘包/非法帧单测 |
| 新 HTTP 功能（路由/中间件/新状态码） | 先改 `HttpResponse::ReasonPhrase` 或 handler 层；路由建议在 `HttpServer` 之上做 `Router` 适配而不是侵入 `HttpServer` | 保持 `HttpSession/HttpTransport` 边界 |
| 新传输（内存/QUIC/pipe） | 实现 `HttpSession` + `HttpTransport`，注入 `HttpServer(loop, transport)` | 参考 `PlainSession`/`TlsServerTransport`，注意连接关闭回调时序 |
| 新 Poller 后端（io_uring） | 新增 `XxxPoller : Poller`，在 `EventLoop` 构造注入 `PollerFactory` | 当前 `Channel` friend 限制需先解耦（D1） |
| 新定时消费者 | `EventLoop::RunEvery/RunAfter/RunDailyAt` | 回调在 loop 线程；周期任务自取消安全；超长延迟自动进溢出链表 |
| 新日志后端 | `Logger::SetSink` / 独立 `Logger` | 支持 `immediate` 语义；FATAL 额外写 stderr |
| 新信号处理 | 构造 `SignalSource(loop, {sigs}, cb)` | 必须在其它线程创建前、loop 线程构造/析构 |
| 新 UDP 可靠性策略 | `ArqSession`（或拆分后的 `ArqSender/ArqReceiver`） | 保持单 peer/顺序分片前提；更新 `Stats` 与丢包测试 |
| 新 TLS 能力（客户端/ALPN） | 新增 `mgkl_tls` 中会话类实现对应接口 | 不把 OpenSSL 引入 `mgkl_core` |

### 13.2 修改现有组件的兼容策略

- 本仓库为个人学习项目、无外部消费者（README），可进行破坏性 API 重命名；建议在重构分支按 Conventional Commits 拆小提交，并保留 `[[deprecated]]` 别名仅对高价值符号（如 `SetResuePort`）过渡一个提交。
- 修改线程/生命周期契约时，同步更新头文件注释并补 TSan 压测验证（`bench/tsan_stress.sh`）。
- 修改协议帧格式必须升级 `version` 字段或同步更新测试与文档（`ROADMAP.md`/README）。

---

## 14. 架构模式代码示例

### 14.1 层分离：传输无关的 HTTP 会话

```cpp
// src/http/http_server.cc (节选) — PlainSession 把 TcpConnection 适配为 HttpSession
class PlainSession : public HttpSession,
                     public std::enable_shared_from_this<PlainSession> {
 public:
  explicit PlainSession(TcpConnectionPtr conn) : conn_(std::move(conn)) {}
  void Start() {
    std::weak_ptr<PlainSession> weak = shared_from_this();
    conn_->SetMessageCallback(
        [weak](const TcpConnectionPtr&, Buffer* buf, Timestamp ts) {
          if (auto self = weak.lock())
            if (self->message_callback_) self->message_callback_(*buf, ts);
        });
  }
  EventLoop* GetLoop() const override { return conn_->GetLoop(); }
  bool Send(const std::string& data) override { return conn_->Send(data); }
  void Shutdown() override { conn_->Shutdown(); }
  void ForceClose() override { conn_->ForceClose(); }
  ...
 private:
  TcpConnectionPtr conn_;
  MessageCallback message_callback_;
  CloseCallback close_callback_;
};
```

**模式要点**：weak 捕获避免 callback 与 session 互相强引用；session 生命周期由 transport 的 map 与 `HttpServer::SessionState` 协同管理。

### 14.2 跨线程生命周期：DNS 解析线程回投

```cpp
// src/net/connector.cc (节选) — detached resolver + weak_ptr + generation + Poster
const uint64_t generation = ++resolve_generation_;
std::weak_ptr<Connector> weak_self = shared_from_this();
std::shared_ptr<EventLoop::Poster> poster = loop_->GetPoster();

std::thread([weak_self, poster, host, port, generation]() {
  ... getaddrinfo ...
  auto self = weak_self.lock();
  if (!self) return;
  poster->Post([self, resolved, ok, host, generation]() {
    if (generation != self->resolve_generation_) return;  // stop/restart 作废
    if (!self->active_) { self->state_ = kDisconnected; return; }
    self->retrying_ = false;
    if (ok) { self->server_addr_ = resolved; self->Connecting(); }
    else { LOG_ERROR(...); self->state_ = kDisconnected; self->Retry(); }
  });
}).detach();
```

**模式要点**：任何脱离 loop 生命周期的异步来源都不得捕获裸 `EventLoop*`；`Poster` 加锁校验 `alive_`；代数（generation）防止旧回调污染新状态。`Connector` 当前为此承担较高复杂度，是第 17 节简化候选。

### 14.3 协议扩展点：Codec 契约

```cpp
// include/mgkl/codec/codec.h
class Codec : NonCopyable {
 public:
  using MessageCallback = std::function<void(const CodecMessage&, Timestamp)>;
  virtual CodecStatus Decode(Buffer& buf, Timestamp receive_time,
                             const MessageCallback& cb) = 0;
  virtual std::optional<std::string> Encode(const CodecMessage& message) const = 0;
};
```

调用方（`example/test_server.cc`、`test/codec_test.cc`）在连接 `MessageCallback` 中反复调用 `Decode`；注意一个连接需复用同一 codec 实例（适配器契约要求）。

### 14.4 定时门面与注入缝

```cpp
// include/mgkl/reactor/wall_clock.h
class WallClock : NonCopyable {
 public:
  virtual time_t NowSeconds() const = 0;
  virtual int64_t NextDailyDelayUs(int hour, int min, int sec) const = 0;
  ...
};

// src/reactor/event_loop.cc (节选) — 墙钟调度用 next_delay 动态重算
EventLoop::TimerId EventLoop::RunDailyAt(int hour, int min, int sec, Functor cb) {
  AssertInLoopThread();
  auto clock = wall_clock_;
  auto next_delay = [clock, hour, min, sec]() {
    return clock->NextDailyDelayUs(hour, min, sec);
  };
  return time_wheel_.Schedule(next_delay(), std::move(cb), next_delay);
}
```

---

## 15. 架构决策记录（ADR）

| ADR | 决策 | 背景/约束 | 后果（正/负） | 状态 |
| --- | --- | --- | --- | --- |
| ADR-01 | **Linux only，不提供可移植层**；直接用 epoll/signalfd/timerfd/eventfd/accept4/sendfile | 学习项目，最大化利用 Linux 特性 | 正：实现直接、行为可控；负：无法跨平台，需在文档声明 | 锁定（`ROADMAP.md`） |
| ADR-02 | **one loop per thread + 主从 Reactor**，`EventLoopThreadPool` 轮询分配 | muduo 启发；需支持多核 IO 且保持连接内串行 | 正：无连接内锁、线程亲和性清晰；负：跨线程只靠队列，连接表在 base loop | 锁定 |
| ADR-03 | **保留 `Poller` 抽象但只有 epoll 后端** | 为 io_uring 留接缝；路线图明确不做 select/poll/kqueue | 正：测试可注入 `FakePoller`；负：`Channel` friend 具体类造成耦合（待清理） | 演进中 |
| ADR-04 | **回调驱动 + `shared_ptr` 连接生命周期**（`enable_shared_from_this`、`Channel::Tie`） | 多线程下连接随时可能关闭；避免 UAF | 正：TSan 清零、跨线程发送安全；负：对象引用图复杂（session/transport/server 三层持有） | 已加固（`refact`） |
| ADR-05 | **错误返回 `Status` + `CodecStatus`，编程错误 `LOG_FATAL`/`assert`** | 避免异常、启动期可诊断、错误路径不抛异常 | 正：契约明确；负：错误类型分散、`Status` 与解析状态未统一 | 已建立，待统一 |
| ADR-06 | **TLS 作为独立库 `mgkl_tls`，用 `HttpSession/HttpTransport` 注入 `HttpServer`** | 保持 `mgkl_core` OpenSSL-free；TLS 状态机复杂 | 正：依赖隔离、可替换传输；负：`TlsSession` 与 `TcpConnection` 双缓冲/背压语义不透明；transport 适配重复 | 已建立，待收敛 |
| ADR-07 | **HTTP/1.1 仅支持 Content-Length（拒绝 chunked），单 handler、pipelining 按序、空闲定时回收** | 控制 M6 范围 | 正：边界清晰、安全校验简单；负：不满足通用 Web 代理/流式上传；解析器双实现 | 有范围限制，待合并解析器 |
| ADR-08 | **时间轮（3×64@100ms）+ 溢出链表 + `WallClock` 注入** | 需要 heartbeat/keepalive/墙钟调度/DST 处理 | 正：O(1) 插入、纯函数墙钟可测；负：`RunAt` 混用墙钟/单调钟；`next_delay` 重算与重复任务生命周期需谨慎 | 已建立，待消时钟域歧义 |
| ADR-09 | **自研简化 ARQ（不复用 KCP、无拥塞控制/FEC/流模式）** | 学习协议实现；KCP 仅作 bench 对照 | 正：范围可控、可解释；负：性能低于 KCP（1% 丢包 bulk 16.8 vs 24.6 MiB/s）；`ArqSession` 单类过重 | 锁定为 toy 定位 |
| ADR-10 | **日志默认同步 `Logger` + 可选 `AsyncLogging` 双缓冲，sink 可注入；FATAL abort** | 学习异步日志且不强制所有消费者引入线程 | 正：灵活、队列有界；负：热路径 `LOG_INFO` 未降级、宏/singleton 难注入上下文；生命周期与 loop 绑定 | 待优化 |
| ADR-11 | **真实时钟 + 真实 socket 测试（doctest），sanitizer 互斥构建，无 CI** | 路线图限定；TSan 为核心验收 | 正：覆盖真实系统调用与并发；负：测试较慢、缺确定性时钟单测、无自动门禁 | 锁定（可增补） |
| ADR-12 | **无 install/export、无虚拟时钟、无 chunked/HTTP2/QUIC/TLS 客户端** | 明确 out of scope | 正：复杂度可控；负：作为通用库能力有限（预期内） | 锁定 |

---

## 16. 架构治理

### 16.1 现有机制

- **编译门禁**：`-Wall -Wextra -Werror` 默认开启，警告即失败。
- **并发门禁**：`ENABLE_TSAN/UBSAN/ASAN` 互斥；`bench/tsan_stress.sh` 汇总单测 + 混合连接/文件发送/RST 风暴 + 24 连接 echo 风暴日志，要求 sanitizer 流零告警。
- **契约文档**：头文件注释详细记录线程亲和性/生命周期/可重试 errno/锁定决策；README 与 ROADMAP 记录每里程碑 "problem → approach → data"。
- **测试**：ctest `unit`、`unit.dryrun`、`mgkl_udp_bench_smoke`；83 个 doctest case / 559 assertions（README 基线）。
- **代码风格**：Google C++ Style（`.clang-format`），文件命名 snake_case，类型 PascalCase，常量 kPascalCase，成员 snake_case + `_`。

### 16.2 治理缺口与建议

| 缺口 | 建议 |
| --- | --- |
| 无模块依赖方向检查（include 方向、跨层 include 无自动校验） | 目录已按模块划分（`include/mgkl/<module>/`、`src/<module>/`），但建议引入轻量脚本检查 include 方向（如 `http` 实现不得 include `net` 具体类，详见 D2） |
| 无 CI | 至少增加本地 `scripts/check.sh`（format/compile/ctest/sanitizer 冒烟），后续可接 GitHub Actions |
| 测试单二进制 | 按模块拆分 `mgkl_core_tests` / `mgkl_http_tests` / `mgkl_tls_tests`；ctest 按 label 并行 |
| 显式源列表需手动维护 | `src/CMakeLists.txt`/`tls/CMakeLists.txt` 已无 GLOB；新增源文件须同步登记，或用 `CONFIGURE_DEPENDS` 折中 |
| 架构文档与代码可能漂移 | 本文档作为重构基线；每个重构阶段结束更新“实际依赖/组件”章节；ADR 变更需追加编号 |
| 公共 API 无版本/稳定性标注 | 在头文件用注释标注 `Stable`/`Experimental`/`Internal`（或迁移到 `include/mgkl/detail/`） |

---

## 17. 重构蓝图（To-Be 与实施路线）

### 17.1 目标架构

> 下图是**逻辑模块视图**，用于表达依赖方向与职责归属；模块物理目录已在本次重组落地（`include/mgkl/{base,reactor,net,codec,http,log}/` 与 `src/` 同构，TLS 在 `tls/include/mgkl/tls/` + `tls/src/`）。图中尚未落地的职责拆分（如 `ArqSession` 拆 Wire/Sender/Receiver、HTTP 合并解析器等）按 Phase 2+ 推进。

```mermaid
flowchart TB
    subgraph APP["应用层"]
        A1["examples / tests / bench"]
    end
    subgraph PROTO["协议层"]
        P1["http/ (单一 Parser + Router 可选)"]
        P2["codec/ (Codec + LengthPrefixed + 可选 Pipeline)"]
        P3["arq/ (Wire + Sender + Receiver)"]
    end
    subgraph TRANSPORT["传输/会话层"]
        T1["tcp/ (TcpServer, TcpConnection, Connector, TcpClient)"]
        T2["session/ (HttpSession, HttpTransport, SessionRegistry)"]
        T3["tls/ (mgkl_tls: TlsSession, TlsContext)"]
        T4["udp/ (DgramEndpoint)"]
        T5["timer/ (TimeWheel, WallClock, Clock)"]
        T6["signal/ (SignalSource)"]
    end
    subgraph REACTOR["Reactor 核心"]
        R1["EventLoop (PIMPL 可选)"]
        R2["Channel / Poller / EPollPoller"]
        R3["EventLoopThread / Pool"]
    end
    subgraph BASE["基础"]
        B1["Buffer / AnyAddress / Socket / ScopedFd / Status / Timestamp"]
        B2["logging/ (Logger, AsyncLogging, LogFile)"]
    end
    APP --> PROTO --> TRANSPORT --> REACTOR --> BASE
    TRANSPORT --> BASE
```

**目标原则**（保持既有架构优点，只收敛债务）：

1. **依赖单向、头文件轻量**：公开头只前置声明；内部细节进 `detail/` 或 PIMPL；HTTP 层头文件不传递暴露 TCP/Reactor。
2. **一个职责一个实现**：HTTP 解析只有一份；连接→会话注册表只有一份；TLS 适配器与明文适配器不再复制关停流程。
3. **`Codec` 角色明确**：要么提供 `CodecConnection`/pipeline 将其纳入主路径，要么明确降级为“示例/适配接口”并停止在文档中暗示其为框架核心（建议前者小步实现：提供把 `Codec` 挂到 `TcpConnection` 的薄适配器即可）。
4. **时钟域清晰**：`Clock` 抽象区分 monotonic 与 wall；`RunAt` 明确语义（基于注入时钟的绝对时间），避免 `gettimeofday` 与 `CLOCK_MONOTONIC` 混用。
5. **热路径零日志税**：`LOG_INFO` 不进入 poll/事件分发路径；提供编译期级别/连接维度 trace 开关。
6. **错误域统一**：`Status` 支持协议/解析错误映射；API 文档标注返回值/回调语义；可重试 errno 处理在所有读写路径一致。
7. **构建与测试模块化**：显式 CMake 源、分模块测试、可脚本化门禁；`ScopedFd`、命名拼写、未使用 include 等表面债一次清理。

### 17.2 分阶段路线（建议执行顺序）

> 每一阶段独立成 PR/commit 序列，阶段结束必须：ctest 全绿 + `tsan_stress.sh` 零告警 + 关键基准无明显回退（Debug 基线：HTTP ~40k req/s，echo 1M+ req/s 视环境，UDP ARQ 参考 README）。

#### Phase 0 — 基线固化（1–2 天）

- 记录当前测试结果、sanitizer 结果、wrk/echo/UDP 基准到 `bench/`。
- 将现有 83 cases 按被测模块打 doctest `TEST_SUITE` 标签。
- 新增 `scripts/check.sh`（configure → build → ctest → 可选 sanitizer 冒烟）。
- **验收**：任意新分支可一键复现基线；不做功能改动。

#### Phase 1 — 构建与目录边界（已完成主体，剩余低风险清理）

- **已完成（`refactor: organize headers and sources by module`）**：
  - 公开头迁入 `include/mgkl/{base,reactor,net,codec,http,log}/`（39 个），`src/` 同构；TLS 公开头迁入 `tls/include/mgkl/tls/`，`tls_session.*` 收进 `tls/src/`（D9 解决）。
  - 所有 include 改为 `#include "mgkl/<module>/<header>.h"`（TLS 为 `mgkl/tls/...`）；头保护宏同步为 `MGKL_<MODULE>_..._H_`；`connector.h` 冗余的 `socket.h` include 已删除（D5 解决）。
  - `src/CMakeLists.txt`、`tls/CMakeLists.txt` 改为显式源列表，移除 `file(GLOB)`；`tls` 新增 PUBLIC `tls/include` 与 PRIVATE `tls/src`。
  - ROADMAP 的“headers stay flat”锁定项已改为按模块目录。
- **剩余**：
  - 拆出 `include/mgkl/base/scoped_fd.h`（D7）；`detail::Next*` 移入 `src/reactor/wall_clock.cc` 或 `include/mgkl/detail/`（D6）。
  - 修拼写 `SetResuePort → SetReusePort`、`Listenning → Listening`（D8，全仓库同步改）。
  - 评估把 `reactor/epoll_poller.h` 等实现专用头下沉 `src/`（本轮未动以控制 diff）；补 `scripts/check.sh` 与 include 方向检查。
- **验收**：`ctest` 全绿（重组后 3/3 passed）；`git diff -M` 仅包含移动、include/守卫改写与 CMake；无行为变化。

#### Phase 2 — Reactor 核心解耦（3–5 天，中低风险）

- **Poller/Channel**：移除 `friend class EPollPoller`；把 `index_`/事件簿记改为 `Poller` 内部 `unordered_map<Channel*, PollerState>`，`Channel` 只保留 `events_/revents_` 与回调；或保留 `friend class Poller` 但 `EPollPoller` 通过基类受保护方法操作。
- **EventLoop 稳定性**：
  - `Wakeup()` 与 `~EventLoop` 的 `wakeup_fd_` 生命周期加明确的关闭态原子/锁，消除“检查 `looping_` 后 close”理论窗口（或要求 `Wakeup` 只能在 `looping_` 期间由持有 loop 引用者调用并在析构前置 `looping_=false` 后 join 投递线程）。
  - 增加 `Clock` 抽象：`MonotonicClock`/`WallClock`；`RunAt` 改为 `clock_->Now()` 计算（默认 monotonic 或按 API 文档明确用 wall 时钟）。
  - 评估 `EventLoop` PIMPL 化以缩减公开头（`include/mgkl/reactor/time_wheel.h`/`include/mgkl/reactor/wall_clock.h` 不再被强制传递包含）。
- **Connector 简化**：把 DNS 解析封装为独立 `Resolver` 组件（单一职责，便于单测）；`TcpClient`/`Connector` 状态机用 `assertInLoopThread` 覆盖所有 loop 入口；`Retry` 常量进 `ConnectorOptions`。
- **验收**：`test_event_loop`、`test_client`、`timer_test` 全绿；TSan 压测零告警；新增 FakePoller 并发/`Poster` 单测。

#### Phase 3 — 传输/会话适配收敛（3–5 天，中风险）

- 抽出公共 `SessionRegistry<TcpSession>`（或 `TcpSessionTransport<SessionFactory>` 模板）：统一 `TcpServerTransport` 与 `TlsServerTransport` 的 `sessions_ + mutex_ + OnConnection/NotifyClosed` 流程；放到 `src/net/tcp_session_transport.h`（内部头）。
- 将 `PlainSession`/`TcpServerTransport` 从 `src/http/http_server.cc` 拆出到独立源文件（如 `src/net/plain_http_transport.cc`），HTTP 源只依赖 `HttpSession/HttpTransport` 头。
- 修复 D3：`MakeTlsTransport` 收入匿名命名空间/`detail`。
- `TcpConnection` 瘦身（可分两步）：
  1. 抽出 `OutputBuffer`/写队列（管理 output buffer、EPOLLOUT 状态、高水位回调、`FileSendTask`）。
  2. 修正 `HandleRead` 对 `IsRetryableErrno` 的处理（EAGAIN/EINTR 不关连接）。
  3. 评估 `FileSendTask` 队列（多文件任务）或明确单任务契约并文档化。
- **仍保留**：`TcpConnection` 对外回调签名不变（必要时提供兼容 typedef）。
- **验收**：HTTP/HTTPS 功能与压测不降；新增 fake transport 单测验证 `HttpServer` 只依赖 `HttpSession`；`tsan_stress.sh` 通过。

#### Phase 4 — 协议层统一（3–5 天，中风险）

- **HTTP 单一解析器**：让 `HttpRequestParser::Parse` 在切帧时直接填充 `HttpRequest`（合并 `HttpRequest::Parse` 的解析逻辑），删除重复的 `Lower/Trim/ParseContentLength`；`HttpRequest::Parse` 可保留为测试辅助或委托给 parser。
- **Codec 定位**：
  - 方案 A（推荐，小步）：新增 `CodecSession`/`CodecConnection` 适配器（或 `TcpCodecPipeline`），把 `Codec::Decode/Encode` 接入 `TcpConnection` 消息路径，替换 `example/test_server.cc` 手工驱动；使 `Codec` 成为真实扩展点。
  - 方案 B：明确 `Codec` 仅作为兼容性示例接口，文档降级，`HttpCodec` 删除或迁移测试专用。
- **TLS 背压**：为 `HttpSession::Send` 增加可选的“可写/背压回调”或在 `TlsSession` 中检测底层 `TcpConnection` 高水位并停止 `SSL_write`/限制 `pending_write_` 策略；明确两级缓冲的职责与上限。
- **ARQ 拆分**：抽出 `ArqWire`（24B 头编解码 + 校验，纯函数单测）与 `ArqSender`/`ArqReceiver`（或至少把常量收敛为 `ArqOptions`）；保持 wire 兼容。
- **验收**：新增解析器/ArqWire 单测；HTTP 压测与 TLS 握手回归通过；`test/codec_test` 覆盖 adapter 接入路径。

#### Phase 5 — 运行时与横切（2–4 天，低中风险）

- **日志热路径**：移除/降级 `EPollPoller`/`Channel` 的 `LOG_INFO` 到 `LOG_DEBUG` 或编译期 `MGKL_TRACE`；提供连接级 trace 宏（可选）；评估 `Logger` 加锁开销（sink 读取改为原子 `shared_ptr` 或在设置后只读）。
- **配置结构体化**：`ConnectorOptions`、`TcpConnectionOptions`（高水位）、`HttpLimits`、`ArqOptions`、`LogOptions`；默认值不变，inject 到对应类（带默认构造保持兼容）。
- **错误域收敛**：增加 `Status` ↔ HTTP 状态码/`CodecStatus` 映射函数；统一“可重试 errno”辅助函数使用（`IsRetryableErrno` 已在 include/mgkl/base/socket.h，检查所有读写分支）。
- **AsyncLogging**：与 `EventLoop` 的滚动绑定改为显式 `Binder`/`RollScheduler` 或保留现状但补生命周期断言与 TSan 测试；`LogFile::written_bytes_` 改 `int64_t`。
- **SignalSource**：构造失败策略（`LOG_FATAL` vs `Status`）与 `EventLoop`/`Acceptor` 统一。
- **验收**：Echo/HTTP 基准不降；默认运行日志量与性能改善可量化；TSan/ASan/UBSan 全绿。

#### Phase 6 — 测试与文档收口（持续）

- 拆分测试可执行文件（core/http/tls），ctest label；补确定性时钟/假 socket 单测（`ArqSession` RTO/快重传、`Connector` 重试、`TlsSession` pending 写）。
- 更新 README/ROADMAP/本文档；记录 Phase 0 起的 benchmarks 对比表。
- 可选 CI：GitHub Actions 矩阵（Debug + ASan/UBSan/TSan，排除需要真实 cert 的慢测试或全部运行）。

### 17.3 优先级矩阵（影响 × 成本 × 风险）

| 项 | 影响 | 成本 | 风险 | 优先级 |
| --- | --- | --- | --- | --- |
| D1 Channel/Poller 解耦 | 高（扩展性/可测性） | 中 | 中 | P1 |
| D2/D3 HTTP/TLS transport 拆分与符号 | 中高 | 中 | 低中 | P1 |
| HTTP 单解析器 | 高（正确性/可维护性） | 中 | 中 | P1 |
| TcpConnection HandleRead 可重试 errno | 中（稳定性） | 低 | 低 | P0 |
| 热路径日志降级 | 高（性能） | 低 | 低 | P0 |
| Codec 接入主路径或降级 | 高（架构一致性） | 中 | 中 | P2 |
| TLS 背压语义 | 中（正确性/内存） | 中高 | 中 | P2 |
| Clock 域统一 | 中（绝对定时正确性） | 中 | 中 | P2 |
| Connector 拆分 Resolver / 配置化 | 中（复杂度） | 中 | 中 | P2 |
| ARQ 拆分 + 参数化 | 中（可测/可维护） | 中高 | 中 | P3 |
| 目录/构建拆分 + 命名修复 | 中（长期） | 中 | 低 | P1 |
| AsyncLogging 生命周期简化 | 低中 | 中 | 中 | P3 |
| 配置/观测/CI | 中 | 中 | 低 | P2（CI） |

### 17.4 重构约束与非目标

- **不改变**：Linux-only 定位、epoll 唯一后端（除留接缝）、one-loop-per-thread 模型、`mgkl_core` 无 OpenSSL、toy ARQ 协议范围（无拥塞控制/FEC/流模式/seq 回绕）、HTTP/1.1 Content-Length-only 范围、无 install/export、无虚拟时钟强制。
- **兼容性**：无外部消费者，允许破坏性 API 清理；但每个阶段保持可编译、可测试、可回滚的提交粒度。
- **风险控制**：涉及生命周期/线程的改动（Phase 2/3/4）必须跑 TSan 压测；涉及性能路径的改动对照 Phase 0 基线；TLS 改动需 OpenSSL 3.x 实测握手（TLS 1.2 + 1.3）。

---

## 18. 新开发蓝图

### 18.1 新功能开发工作流

1. **定位层**：按第 13.1 节确定落点，不跨层直接调用下层内部类（例如 HTTP 不得直接写 `TcpConnection` 细节）。
2. **定义契约**：在头文件注释写清线程亲和性（在哪个 loop 线程调用/回调）、生命周期（谁拥有、何时可销毁）、错误语义（返回 `Status`/bool/回调）、上限（大小/队列/超时）。
3. **实现最小变更**：优先组合现有抽象（`Channel`、`Timer`、`HttpSession`、`Codec`、`Buffer`、`Status`）；不新增全局变量/单例（除受控 `Logger::Instance`）。
4. **注册与接线**：通过 setter 回调或构造函数注入接入（参考 `SetMessageCallback`、`PollerFactory`、`HttpTransport` 注入）；跨线程回调用 `shared_from_this()`/`weak_ptr` + `RunInLoop/QueueInLoop`，脱离 loop 生命周期的来源用 `Poster`。
5. **测试**：纯逻辑（编解码/解析/时钟计算）做无 IO 单测；涉及 loop 用 `EventLoopThread` + 有界等待；涉及连接用 loopback + 真实 server/client；协议错误/边界值（半包、粘包、超限、非法字段）必测。
6. **验证**：`cmake --build build -j`、`ctest --test-dir build --output-on-failure`；涉及并发改动跑 `./bench/tsan_stress.sh tsan`。
7. **文档**：更新 README 里程碑/架构章节、ROADMAP（若改变范围）、本文档相关章节；重大决策追加 ADR。

### 18.2 组件实现模板

**新增 Codec（协议帧）**：

```cpp
// include/mgkl/codec/xxx_codec.h
class XxxCodec : public Codec {
 public:
  CodecStatus Decode(Buffer& buf, Timestamp receive_time,
                     const MessageCallback& cb) override;
  std::optional<std::string> Encode(const CodecMessage& message) const override;
};
```

**新增 HttpSession/HttpTransport 适配器**：

```cpp
class XxxSession : public HttpSession,
                   public std::enable_shared_from_this<XxxSession> { /* ... */ };
class XxxTransport : public HttpTransport {
 public:
  void SetSessionCallback(const SessionCallback& cb) override;
  void SetThreadNum(int num_threads) override;
  Status Start() override;
  AnyAddress ListenAddress() const override;
};
```

**新增定时任务**：在所属 loop 线程调用 `loop->RunAfter(sec, [weak/self]{...})` 或 `RunEvery`；如需取消，保存 `TimerId` 并在析构/关闭路径 `Cancel`；回调内不得直接销毁所属对象（排队到下一轮 loop 或 `weak_ptr` 守卫）。

**新增配置项**：优先放进对应 `Options` 结构体以防参数膨胀；默认值保持与当前行为一致；不要引入全局可变状态。

### 18.3 常见陷阱清单

- ❌ 在非 loop 线程直接访问/销毁 `Channel`、`TcpConnection`、`HttpServer::SessionState`；必须 `RunInLoop/QueueInLoop`。
- ❌ 跨线程 lambda 捕获 `this` 裸指针或 `const std::string&` 引用；应捕获 `shared_from_this()` 与值拷贝。
- ❌ 在回调中 `delete`/析构当前回调所属对象（`Channel::HandleEventWithGuard` 返回后仍读 `revents_`；连接关闭需走 `ConnectDestroyed`/队列）。
- ❌ 重复解析/重复校验（HTTP 已出现此债）；新增协议应单一解析入口。
- ❌ 在热路径使用 `LOG_INFO` 或构造大 `std::string`；用 `LOG_DEBUG`/trace 开关。
- ❌ 忽略 `IsRetryableErrno` 与 `MSG_NOSIGNAL`；写路径必须防 SIGPIPE，读/写错误需区分可重试。
- ❌ 在 `SignalSource` 之后创建线程（信号掩码继承问题）；构造/析构必须在 loop 线程。
- ❌ 让 `RunAt`/墙钟调度混用单调/墙钟时间源；新代码依赖 `WallClock` 注入而非 `time(nullptr)` 直调。
- ❌ 让 `mgkl_core` include OpenSSL，或让 `include/mgkl/` 暴露 TLS 实现头；TLS 公开头只在 `tls/include/mgkl/tls/`，`tls_session.h` 留在 `tls/src/`，通过 `HttpSession/HttpTransport` 抽象接线。
- ❌ 新增源文件未登记到显式源列表（`src/CMakeLists.txt` / `tls/CMakeLists.txt`）；新增公开头未写 `mgkl/<module>/` 完整 include 路径或未更新头保护宏。
- ❌ 修改线缆格式不升 `version` 或不同步测试/文档；ARQ 单 peer/有序分片前提被破坏时未更新 `invalid_fragments` 处理。

---

## 19. 文档维护

- **生成信息**：2026-12-19，基于 `refact` 分支 `e38030e` 后的目录重组提交（`include/mgkl/<module>/`、`src/<module>/`、`tls/include|src/`）；代码快照与基准（`bench/http_wrk_report.md`）与当前 build 对应。
- **更新触发条件**：新增/删除公共组件；调整线程模型或生命周期契约；修改线缆格式/协议范围；完成 Phase 0–6 任一阶段后更新第 3/4/5/17 节；架构决策变更追加 ADR 并标注旧 ADR 状态（Superseded）。
- **维护责任**：与代码改动同提交更新；每阶段结束运行 `ctest` + `tsan_stress.sh` 并在本文档“验证状态”处记录日期/结果。
- **附录入口**：`README.md`（使用/风格/里程碑数据）、`ROADMAP.md`（决策与范围）、`bench/http_wrk_report.md`（性能基线）、`.clang-format`（格式规范）。
