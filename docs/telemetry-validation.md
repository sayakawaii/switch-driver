# 流采样与丢包监控采集验证记录

2026-12-18，基于 switch-driver `2a66e9c` 的流采样与丢包监控改动。评审参考 SONiC-training `2021c13` 的 [CoPP 与采样](https://github.com/sayakawaii/SONiC-training/blob/2021c13/driver-review/CoPP-Sampling-Review.pptx) 第 4 页。

**结论**　原版已经定义了配置意图、能力判断和 Fake 对象。原版的 [导出器](https://github.com/sayakawaii/switch-driver/blob/2a66e9c/exporters/stubs.cpp) 不产生数据报，SAI 也没有实际下发这两项功能。本次补齐标准 SAI、Linux 报文源和独立导出进程。在 WSL 完成了控制面联测和双栈 UDP 回放。目标 ASIC 的事件来源、硬件采样效果和物理管理口仍需联调。

## 需求逐项对照

| 需求 | 当前实现 | 本机证据与剩余条件 |
|---|---|---|
| IPv4、IPv6 原始流的入、出采样 | 标准 SAI SAMPLEPACKET 绑定端口，Linux psample 提供原包头、方向和采样率 | 回放覆盖四种组合。需验证硬件确实按方向产生样本。 |
| 采样比可配 | SD_SAMPLING 以端口为键，入、出分别设置 1:N。0 或缺省关闭该方向。相同 N 复用对象 | Redis 修改和删除生效。libsaivs 读回 4096。 |
| V9 输出，支持双栈采集器 | 每个样本带一份模板和一条数据记录，模板 256 为 IPv4，257 为 IPv6。计数未乘 N，无流缓存聚合 | 逐字段解析两个地址族的 UDP 收包。原始流与采集器地址族互相独立。 |
| 采样从管理口发出 | SD_EXPORTER 的 interface 必填，使用 SO_BINDTODEVICE | lo 实测，错误接口拒绝启动。需在实际管理网口和 VRF 抓包。 |
| 丢包采集器可指定 IPv4 或 IPv6 | 独立的 dropmon 配置，使用 JSON v1 over UDP | 两个地址族都已收包。需求未指定丢包线格式，需对接接收方。 |
| 转发异常，如 FIB miss | TAM 选择 LPM4/LPM6 miss，对应 ipv4_lpm_miss、ipv6_lpm_miss | 验证通知分类。路由查找失败后是否最终丢弃，还要核查 CPU 处理。 |
| 缓存满 | TAM 订阅缓存事件，仅把 tail_drop 映射成 buffer_full | 不能将任意缓存事件视作缓存满。队列号只在来源提供时携带。 |
| 转发策略丢弃，如 ACL deny | TAM 选择入方向 ACL_ANY，导出端识别入、出方向 flow_action_drop | 通过模拟接口和报文回放。需核对设备 ACL 计数和原因码。 |
| 内外层头 | 解析 VXLAN、IP-in-IP，提取可用的两层地址、协议、端口以及 VXLAN VNI。header_hex 上限 256 字节 | 回放验证外层 IPv4、内层 IPv6、VNI 5000，关闭内层头后不导出内层字节。截断时不会补造字段。 |
| 丢包从管理口发出 | 与流采样共用 UDP 发送逻辑，可独立选出口 | lo 实测。netdev 筛选事件入端口，interface 指定报告出口。 |

## 复现结果

WSL2 Ubuntu 22.04，Linux 6.6.87.2，GCC 11.4，Redis 6.0.16。依赖使用项目锁定的 swss-common `46f427b`、sairedis `9ed162a` 和 SAI `5664fda`。依赖在工作目录内编译，VS 使用锁定版本源码及生成的元数据，未部署容器拓扑。测试启动私有 Redis，TCP 端口关闭，每个实例只使用临时 Unix socket。

| CTest 分组 | 执行内容 | 结果 |
|---|---|---|
| unit | 现有转发和解析回归，新增配置、Fake、Netlink 消息、内外层解析和 V9 编码 | 52 项通过 |
| telemetry_udp | 回环 IPv4、IPv6 接收端，独立解析 V9 模板及记录、验证丢包 JSON、筛选和错误配置 | 4 项通过 |
| sai | 10 项 libsaivs 测试，另有 3 项替换 SAI C 函数表的故障注入测试 | 13 项通过 |
| telemetry_db | 完整 switch-driver 可执行文件，shadow + Fake，真实 APPL_DB、CONFIG_DB 订阅与两种导出进程读取配置 | 通过 |

[测试日志摘录](telemetry-wsl.log)保留了实际输出。模拟测试覆盖双向端口绑定、失败回滚、共用通道、TAM 更新和资源释放。VS 实测采样对象的创建、读回和删除。回放在内核事件解码后的接口注入，Netlink 属性解析由独立单测覆盖。这里没有测量 ASIC 采样概率、满载丢包率、线速吞吐或管理口出流。

### 运行方式

- Linux 和 WSL 环境可按 [README](../README.md) 使用便携构建，或在项目开发镜像中运行 `scripts/dev.sh test`。便携构建只需要 C++20、CMake、GoogleTest、nlohmann-json、Python 3 和双栈回环。额外提供 SAI 头文件可运行接口模拟测试。
- [配置示例和回放格式](../exporters/README.md)列出各表、V9 字段和丢包 JSON。原始 APPL_DB 由 SONiC 的管理进程维护，SD_ 前缀的 CONFIG_DB 表为本项目扩展。

## 实机联调条件

1. 核对目标平台的 SAI、SDK 和内核。当前内核未启用 CONFIG_PSAMPLE，普通 WSL 用户也不能订阅 NET_DM 硬件事件。确认目标平台提供 psample/packets 和兼容的 NET_DM/events。只有确认支持后，才在对应平台配置中指定 standard、egress_sampling 和 drop_monitor=tam。仓库自带 vs 默认关闭出方向和丢包，th5、th6 的专用实现仍返回 Unimplemented。
2. 准备端口与 CoPP 策略，确认 sample_packet 属于允许 copy 或 trap 的限速组。先低速发送已知数量的 IPv4 和 IPv6 报文，核对样本方向、接口索引、原包长度和统计比例。抓包区分未采到、CoPP 限速和 UDP 丢失。
3. 在隔离环境分别触发查表失败、队列尾丢弃、ACL 丢弃，核对计数及实际通知。标准 TAM 默认请求每秒至多 1000 份报告、突发 100 份，截取 256 字节。需要同时检查限速与隧道头的可见性。厂商 MoD 私有格式需要独立适配，详见 [NET_DM 说明](../exporters/NET_DM.md)。
4. 分别运行 `sd-exporter netstream` 和 `sd-exporter dropmon`。确认进程所在网络命名空间可访问报文源和管理接口。对管理口和接收端同时抓包，检查源地址、端口、模板、采样率、丢包字段和内层头开关。若采集器要求聚合流或专用丢包协议，需先确认格式。
5. 删除测试配置，恢复端口、CoPP 和监控设置，确认采样对象与本次创建的 TAM 会话释放，其他会话不受影响。

协议和接口参考 [RFC 3954](https://www.rfc-editor.org/rfc/rfc3954.html)、[SONiC sFlow 设计](https://github.com/sonic-net/SONiC/blob/master/doc/sflow/sflow_hld.md)、[Linux devlink trap](https://docs.kernel.org/networking/devlink/devlink-trap.html) 和 [SAI TAM 头文件](https://github.com/opencomputeproject/SAI/blob/5664fda1e55bc7d3ce95505c04b59e32f6d8c3a1/inc/saitam.h)。
