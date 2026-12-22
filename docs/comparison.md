# SONiC 离线对比与联调

首轮对比可在没有团队仓库访问权限的电脑上演示。团队成员可在内网检出版本后导出最小基线，在内网完成对比。两个 Python 工具只读本地文件和 Git 元数据，不访问 GitLab、Redis 或外部服务。

## 先看演示

完成 [安装](installation.md) 后，执行 `./sd demo`。Full 模式会先在独立环境运行 E2E，比较虚拟 SAI Shadow 的实际输出和预设的原版 ASIC 参考快照。Lite 模式没有驱动主程序，使用下文的双模拟快照。两种模式都会重新运行各自支持的测试，收集证据后生成 `build/review/index.html`。任何一组测试失败时先看终端日志，之前成功生成的报告不会自动更新。

使用 `./sd benchmark --samples 100` 可单独更新 `build/review/evidence.json`。使用 `./sd report` 和 `./sd baseline` 可以直接调用下列同名 Python 工具。

### 无需编译的双模拟演示

在仓库根目录执行以下命令。只需要 Python 3.10 或以上版本的标准库。

```bash
python3 tools/review/report.py --demo --team-sai 16.1 --out build/review
```

浏览器直接打开 `build/review/index.html`。同目录下的 `report.json` 便于归档和 CI 解析。

* 两边的**转发表均为模拟数据**。原版使用 [ASIC_DB 参考快照](../tools/compare/testdata/asic_orchagent.json)。驱动样本特意将一条双路径 ECMP 改成单路径，结果应为 20 项一致、1 项不同和 3 项豁免。选择“路由”可下钻到具体差异。
* “路由回放”没有导入驱动事件时使用四步模拟。将最少路径数从 1 切到 2，可看到单路径降级时的决策变化。回放只根据阶段和路径数给出提示，不会操作 BGP。实际判定需再检查代次、租约和读回结果，见 [路由状态回报](state-loop.md)。
* 仅在显式传入 `--evidence` 时展示驱动的测试、测量和采集记录。即使与演示快照放在同一页，它们的证据来源也各自独立。没有数据的单元格显示为未验证或空值。
* `--team-sai 16.1` 只记录待核验的版本标签。不能从这个标签推断开源 SAI API 版本、二进制兼容性或厂商 SDK 的能力。

## 内网导出基线

团队维护者在可访问 GitLab 的开发机上执行。不需要提供账号、令牌、GitLab 地址或源码。以下示例以只读的本地 `sonic-buildimage` 工作区和实际构建使用的 `saiversion.h` 为准。

```bash
python3 tools/review/baseline.py \
  --repo ~/src/sonic-buildimage \
  --sai 16.1 --sai-header ~/sdk/include/sai/saiversion.h \
  --out private/team-version.json
```

没有头文件时可以省略 `--sai-header`。元数据包括当前 HEAD、提交中锁定的 SWSS、SWSS Common、sairedis 等子模块引用，以及所提供的头文件版本。只有对应的 sairedis 对象在本地可读时才能解析其 SAI 引用。未提交的修改、远端分支和运行中镜像不在这个范围内。导出时间不代表快照采集时间。

完整比较需要三份使用相同输入、拓扑和故障阶段的快照。人员和工具的分工建议如下。

| 版本 | 采集端 | 需要的文件 |
|---|---|---|
| A 原版 | 上游参考镜像 | 已导出的 ASIC_DB 和端口、队列名映射 |
| B 团队 | 运行团队补丁的同版本镜像 | 同格式 ASIC_DB，可附带功能验收记录 |
| C 驱动 | 与 B 相同的输入，Shadow 使用私有虚拟 SAI | 驱动 `--dump-json` 输出，可附带独立环境的测试证据 |

原版与团队版的快照格式为 `{"asic": {...}, "counters": {...}}`，参见上面的参考快照。对比仅支持单交换机的默认 VRF，请先隔离其他 VRF。重复前缀、多个路由 VRF 或多个交换机标识会被拒绝。检测到单个 VRF 仍需人工确认其为默认 VRF。不要在共享环境定时执行旧版比较工具的整库扫描。

```bash
# 场景编码由双方约定，原版、团队、驱动使用相同的拓扑和输入编号。
CASE=spine1-steady-v1
python3 tools/review/baseline.py --scenario "$CASE" \
  --repo ~/src/sonic-buildimage --sai 16.1 \
  --snapshot private/team-asic.json --evidence private/team-results.json \
  --out private/team.json

python3 tools/review/report.py --scenario "$CASE" \
  --upstream private/original-asic.json --team private/team.json \
  --driver private/driver.json --evidence private/driver-results.json \
  --out build/compare
```

`--team` 和 `--upstream` 都可以接受原始 ASIC 快照或基线文件。每份导出文件均应使用新文件名。导入仅有版本的基线时，页面会显示版本信息，并将涉及该版本的差异比较标为缺少快照。快照缺失与零差异是两种结果。没有团队输入时可省略 `--team`。导入真实快照时不要使用 `--demo`。

## 数据范围与脱敏

基线文件请留在内网。默认的元数据导出不包含代码、提交信息、远端 URL 或用户名。显式添加 `--snapshot` 会在基线 JSON 中保留归一化的真实网络标识、地址和转发表内容。建议将所有输入保存在 Git 忽略的 `private/` 下，输出目录使用 `build/`。

普通报告只展示实采转发表的汇总，路由回放中使用临时代号。报告仍包含你主动提供的提交 ID、版本、场景、环境、用例名称、指标名称、遥测描述与数值，分享前请审核这些字段。报告是单文件，JSON 内嵌于 HTML，不能靠隐藏网页页面来保护数据。仅在获准的内网环境使用 `--include-details`，它会附带最多 500 个差异样本、路由键、测试说明和负责人、工单等信息。团队侧私有测试详情应在导出和生成报告两步都显式开启。部署平台导入报告时需使用与本项目渲染脚本匹配的受信版本。

## 证据格式

下面是一个未执行的用例示例，各段均可省略。实际测试请填写真实的采集时刻和运行环境。版本号与采样数据不能混用不同构建。

```json
{
  "version": "team-build-id",
  "environment": "isolated-lab",
  "features": {"ecmp": {"stage": "unknown"}},
  "tests": [{"name": "ecmp_member_loss", "status": "skip"}],
  "metrics": {},
  "routes": [],
  "telemetry": []
}
```

| 字段 | 约定 |
|---|---|
| `captured` | 取证时间，建议带时区的 ISO 8601 时间 |
| `tests[]` | `name`、`status` 和可选 `detail`。结果为 `pass`、`fail` 或 `skip` |
| `metrics` | 以指标 ID 为键，每项有数值 `value`、单位 `unit` 和可选 `label`。只有相同 ID 和单位才在同一行展示 |
| `routes[]` | 以采集顺序给出 `prefix`、`phase`、非负整数 `active`、`requested`、`sequence` 以及可选 `reason`。回放读取驱动侧事件，建议每次只导入同一代次 |
| `telemetry[]` | `type`、`description`、非负整数 `count` 和 `status`。标明回环回放、VS 或真机采集条件 |
| `features` | 以功能 ID 为键，每项有 `stage` 和可选 `owner`、`ticket` |

可用功能 ID 为 `routing`、`ecmp`、`feedback`、`audit`、`copp`、`qos`、`netflow`、`drop`、`vlan`、`vrf`、`vxlan`、`warm`。可用阶段为 `unknown`、`unsupported`、`partial`、`implemented`、`software`、`virtual`、`hardware`。每次里程碑更新阶段和对应测试结果，优先复查 A/B 的团队改动，再检查 B/C 的兼容性。工单建议提供短编号。

## 复现隔离的实际驱动对比

以下命令要求完整的 VS 构建及其运行依赖已在当前环境可用。旧版可执行程序没有 `--sai-version` 标记时会拒绝启动。每个场景使用独立的临时 Redis Unix 套接字，关闭 TCP 端口，退出时清理。无需宿主机的 SONiC 数据库服务。

```bash
SD_E2E_EXPORT=build/e2e ./sd e2e
./sd report --scenario isolated-e2e --strict \
  --upstream build/e2e/asic.json --driver build/e2e/driver.json \
  --out build/e2e-report
```

`isolated-e2e` 特指预设的原版 ASIC 参考数据与真实的虚拟 SAI Shadow 运行结果。正常时应有 21 项一致和 3 项豁免。测试另行删除一条路由，确认工具能检测到缺项。该结果未涉及物理转发或内部 GitLab 团队版本。

## 持续集成与局限

`--strict` 在生成报告后进行检查。缺少驱动或对照快照、模拟演示、无可比较项、场景未标明或不同、有未豁免差异、测试或遥测有失败项时返回 1。输入无效返回 2。测试跳过和缺少性能数据不会自动导致差异检查失败，请按项目验收标准另行判断。工具自身可用 `python3 -B tests/test_review.py -v` 测试。

* 复用 [现有归一化规则](../tools/compare/compare.py)。驱动比较单独列出默认路由、IPv6 链路本地、多播、非端口接口及 SAMPLEPACKET 陷阱的豁免。两个 SONiC 快照之间没有自动豁免。
* 路由目标、端口 QoS、调度器使用次数等只能反映快照状态。没有完整队列名称时 WRED 降为统计使用次数。同步采集困难时先等待协议收敛，再采集第二组快照排除瞬态差异。
* 现有归一化逻辑将无法按 OID 解析的路由目标视为 CPU，需复核缺失引用。表项一致无法替代真实转发、队列行为、硬件上报、对端路由与恢复测试。
* 本地基准包含生产进程与 Redis 查询开销。数值只适用于对应环境和样本规模，跨版本比较前需核对配置、频率、资源限额和测量方法。
