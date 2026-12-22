# 从开发机到 VS 联调

在 WSL2 Ubuntu 22.04 amd64 中按[安装指南](installation.md)执行 `./install.sh`。默认环境不需要 Docker。开发机只需网络连接到软件源和公开仓库，内网代码由团队维护者在本地导入。

## 一次开发迭代

```bash
./sd doctor
./sd test
./sd demo --strict
./sd warm-probe
./sd check-sai
```

- 用浏览器打开 `build/review/index.html`。默认完整演示会启动私有 Redis，比较仓库的 ASIC 参考样本和当次运行的虚拟 SAI Shadow 输出。查看“豁免”和“未覆盖”后再判断覆盖范围。参考样本来自测试数据，不代表当前上游或内网镜像的实机结果。
- 在干净工作区执行 `./sd update`，从当前跟踪分支快进并重跑安装与测试。依赖未变时复用已校验的缓存。本地改动或分支分叉会阻止更新。
- `./sd benchmark --samples 100` 统计在隔离环境中逐条创建黑洞路由的结果。耗时包含启动生产者工具、写 Redis、Fake 后端处理和查询回执的时间。CPU 和峰值内存仅取驱动进程。命令数包括探测流量。比较性能前要在相同主机、编译选项和负载下重复测量。
- 每次推送和 PR 运行 Lite、Full 两组 CI。发布标签 `v*` 或手工执行打包任务会生成带校验文件的部署包和 Docker 归档。取用 Actions 构件时核对提交号和独立校验清单。工作流不自动发布或部署到节点。

## 团队对接

内网维护者按[三方对比指南](comparison.md)导出最小版本清单，补齐原版、团队版和驱动版同一场景的快照。将私有材料放在仓库外或已忽略的 `private/` 下。报告可在浏览器离线打开，也能通过部署平台的 `/driver` 页面在本机载入。页面只信任已审核的渲染脚本。脚本版本改变后应同步更新部署平台的摘要。

| 变更位置 | 对接检查 |
|---|---|
| CLI、YANG、配置生成 | 记录表、键、字段、删除语义。确认采样和丢包字段是否需要映射到 SD_SAMPLING、SD_DROP_MONITOR、SD_EXPORTER |
| FRR、fpmsyncd | 用相同路由输入核查安装、故障、恢复和对端实际通告。Shadow 不发布回执 |
| orchagent、syncd | 比较归一化表项。Replace 会绕过原进程，需逐项迁移内部实现和监控检查 |
| 厂商 SDK | 在内网编译适配器，按下面的检查步骤测试。保留可回退的原版镜像和配置 |

每次变更保留基线 commit、场景、功能负责人、工单、验证层级与测试证据。首次对接先比较默认 VRF 的一个 spine。多 VRF、VLAN、LAG 和真实芯片转发仍须单独验收。

## 版本化交付

```bash
./sd package
REV=$(git rev-parse --short=12 HEAD)
./sd image "switch-driver:$REV"
docker run --rm --network none --read-only "switch-driver:$REV" version
bash tests/smoke_runtime.sh "switch-driver:$REV"
```

使用干净提交打包。开发中的未提交版本带 `-local` 标记，禁止用作正式发布。部署包在 `dist/switch-driver-bookworm-$REV.tar.gz`，有同名 `.sha256` 文件。镜像构建会核对摘要和包内版本。单节点工具只在受信的 VS 实验环境使用。替换产物和校验清单的权限应独立于网页使用者。

| 产物 | 运行边界 |
|---|---|
| Bookworm 部署包 | 在已有 Debian 12 的 VS 实验节点中启动独立 Shadow，依赖该节点兼容的 SWSS Lua 脚本 |
| 独立 switch-driver 镜像 | 默认非特权 Shadow，带 VS 库及所需 Lua。可另起独立 netstream 或 dropmon 进程 |
| 派生 docker-sonic-vs 镜像 | 完整 VS 节点，默认 SD_MODE=off，显式指定 shadow 或 replace |

独立镜像示例需要可读的 SONiC 数据库配置和可访问的 Redis Unix socket。参考配置见 `tools/e2e/database_config.json`。容器的用户和附加组必须满足宿主机 socket 权限。只读挂载不会限制 Redis 命令，优先使用隔离的测试实例。默认 Shadow 不消费生产队列或发布回执。缺少数据库配置时会拒绝启动。

```bash
mkdir -p build/sidecar-state
docker run --rm --network none --read-only --tmpfs /tmp \
  --user "$(id -u):$(id -g)" --cap-drop ALL \
  -v /var/run/redis:/var/run/redis:ro \
  -v "$PWD/build/sidecar-state:/state" "switch-driver:$REV" shadow
```

导出器应单独运行在有权访问对应网络命名空间、内核事件源和管理口的实验环境。先用回放验证 UDP 和采集器，再确认硬件样本实际产生。默认演示不会开启宿主机采集。

## 单节点 Shadow 发布、回滚

```bash
export LAB=clab-fabric
./sd status spine1
./sd deploy spine1 --shadow
./sd status spine1
# 下一次提交重新打包后
./sd upgrade spine1
./sd rollback spine1
./sd stop spine1
```

指定部署包时，命令最后附加文件路径和同目录的校验文件，或通过 `SD_BUNDLE_SHA` 提供已批准的摘要。节点必须是受控的 SONiC VS，运行原版 orchagent 和 syncd，且没有第二个未托管的驱动。脚本锁定容器 ID，先校验包，再切换 `/opt/switch-driver/current`。新进程必须生成含端口的快照。启动失败会尝试恢复旧进程，回退本身失败时明确报错。手动回滚需要至少两次不同版本的成功部署。停止只作用于受管的 Shadow。

使用部署平台时，管理员把审核过的 `tools/lab/sd-node.sh` 安装到实验服务器外层工具包的 `tools/`，在私有环境设置操作令牌、脚本摘要和准入包摘要。具体配置按部署平台文档执行。不要把令牌、真实拓扑或私有镜像上传到本仓库。

容器冒烟测试使用真实 Docker、驱动、libsaivs 和私有 Redis。原版进程名由测试进程模拟。测试检查安装、升级、回滚、故意启动失败后的恢复和停止，不涉及物理链路或 BGP。

## 派生 VS 与接管边界

```bash
export KIT="$HOME/sonic-fabric-lab"
export SD_VS_BASE=docker-sonic-vs:202511
./sd doctor --lab
./sd image-vs
./sd topo shadow spine1
```

生成拓扑后先复核目标节点及输出命令。实验工具可能对整网应用同一镜像，未选中的交换机应保持 `off`。只有在独占实验环境中确认撤流和回退方案后，才考虑 `./sd topo replace spine1`。禁止把 `normal` 或 `replace` 和原版消费者同时连接到同一 APPL_DB。接管前记录旧配置和镜像，接管后检查邻居、ECMP、真实收发和对端路由。失败时用原镜像和配置重建并再次核实。此操作可能影响流量。

## SAI 版本及私有适配

开发环境的 libsaivs 使用锁定的 SAI 1.19.2。团队提供的 16.1 暂按 [OCP SAI v1.16.1](https://github.com/opencomputeproject/SAI/releases/tag/v1.16.1) 检查。确认实际版本以内部构建的 `saiversion.h` 和 SDK 清单为准。

```bash
./sd check-sai /path/to/SAI/inc
# 以下命令只在内网、有匹配的 SDK 和私有适配器时使用
source scripts/bootstrap/env.sh
cmake -S . -B build/vendor \
  -DSAI_INCLUDE_DIR=/path/to/sdk/include/sai \
  -DSD_VENDOR_SAI=/path/to/sdk/lib/libsai.so \
  -DSD_VENDOR_ADAPTER=/path/to/private/programmers.cpp
cmake --build build/vendor --target switch-driver
```

`./sd check-sai` 使用 1.16.1 头文件、测试函数表及刻意报告错误版本的动态库，检验编译和拒绝错误版本的路径。厂商版本在 SAI API 初始化后核对 ABI，成功后才查询接口表。保留私有实现的 `makeVendorProgrammer`，未覆盖的功能可返回空指针以使用内置实现。真实库不能运行 VS 套件或打进 VS 包。

1.16.1 标准头缺少按原因过滤 TAM 事件的属性。标准实现会在建立任何无过滤事件之前返回不支持。厂商扩展、采样方向、缓存丢包事件、管理口发送和实际转发仍需 SDK 与设备验证。驱动输入恢复、独立 VS 检查点和真机无损暖重启分别验收，详见[恢复范围](state-loop.md#restart-and-rescan)。
