# 服务端活跃账号采集

活跃账号指在时间窗口内，至少一次由 Casdoor 鉴权成功、且 `/api/devices/session` 确认设备有效或注册成功的不同账号。以服务端验证后的 subject 去重，每个账号最多计一次。它不是实时在线人数，也不包含游客、控制台管理会话、设备数量或失败请求。

采集器接在已存在的 `/api/devices/session` 响应完成后，不新增客户端请求和公开查询接口。后台每 30 秒生成一次原子快照：

| 路径（账号容器） | 内容 |
| --- | --- |
| `/data/activity-v1.json` | 管理员只读汇总；十五分钟与二十四小时去重计数、计数是否完整、采样时间和连续采集起点。 |
| `/data/activity-private-v1.json` | 最长二十四小时的 HMAC 去重键和最后活动时间，以及本机随机 HMAC 密钥。不要通过浏览器、管理员查看器或日志传输此文件。 |

两份文件均为 `0600`。生产环境 `/data` 来自主机挂载 `/opt/lume-account-web/data`；运行账号为容器 UID 1000。只有现有的管理员 SSH 路径读取汇总。私有文件大小有上限，内存最多跟踪 50,000 个账号。超限的采样丢弃会重置连续采集起点；读写故障不会影响账户校验。重启可以恢复已保存的去重记录，但由于停机可能错过请求，完整性从本次启动重新计算。超过 90 秒未更新应显示数据过期；缺少快照应显示暂不可用，不能解释为零人。

`prepare-service.py` 只对显式传入的、本地账号服务副本操作。它检查经生产文件与运行容器一致性核对的基线 SHA-256，追加独立采集器并改两个集成点。输入树不要复制 `/data`、环境文件、支付证书或其他运行秘密。容器仅可运行一个快照写入进程；回滚时恢复原镜像，不需改变客户端、Casdoor 或数据库。

以 Node 20 从仓库执行定向测试。最后一条使用修改后精确路由、模拟鉴权与回环 HTTP，不发真实账号请求：

```sh
python3 /path/to/account-activity/service/prepare-service.py /path/to/staged-account-service
node --check /path/to/staged-account-service/src/server.js
LUME_ACTIVITY_STAGED_API=/path/to/staged-account-service/src/device-session-api.js \
  node --test /path/to/account-activity/service/account-activity.test.js
```
