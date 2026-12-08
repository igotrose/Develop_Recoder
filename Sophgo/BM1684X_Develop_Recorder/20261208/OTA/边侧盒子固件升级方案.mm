<?xml version='1.0' encoding='utf-8'?>
<map version="1.0.1">
  <node TEXT="边侧盒子固件升级方案">
    <node TEXT="现场刷机" POSITION="left">
      <node TEXT="SD 卡">
        <node TEXT="量产、重装和现场救援，按板型选择对应卡包。" />
      </node>
      <node TEXT="USB">
        <node TEXT="现场连接维护主机，经板型对应的 USB 工具刷写。" />
      </node>
      <node TEXT="TFTP">
        <node TEXT="在可达的刷机网络中，由启动环境获取镜像。" />
      </node>
      <node TEXT="写入范围">
        <node TEXT="按各包刷写脚本核对 GPT、系统区和 DATA。" />
      </node>
    </node>
    <node TEXT="远程升级入口" POSITION="left">
      <node TEXT="仅 SSH｜首期">
        <node TEXT="工程师经 SCP/SFTP 传包，登录盒子执行升级。" />
      </node>
      <node TEXT="平台 OTA｜规划">
        <node TEXT="平台选机派发，设备认证领任务、续传并回报状态。" />
      </node>
      <node TEXT="现场约束">
        <node TEXT="重启后通过原网络和 SSH 授权重连，全程可远程验收。" />
      </node>
    </node>
    <node TEXT="发布包与客户数据" POSITION="left">
      <node TEXT="组件包">
        <node TEXT="服务或工具单独更新，保留旧版本并检查依赖。" />
      </node>
      <node TEXT="启动包">
        <node TEXT="单更 FIT 时核对内核、DTB、驱动及旧系统兼容性。" />
      </node>
      <node TEXT="系统包">
        <node TEXT="配套发布 FIT、根系统和 Sophon 运行时。SPI 单独评估。" />
      </node>
      <node TEXT="数据保留">
        <node TEXT="共享 /data，根系统定制按清单迁移。备份由客户决定。" />
      </node>
    </node>
    <node TEXT="OTA 安装流程" POSITION="right">
      <node TEXT="发布与匹配">
        <node TEXT="签名清单绑定板型、客户版本、源版本、目标和哈希。" />
      </node>
      <node TEXT="收包与暂存">
        <node TEXT="校验签名、布局与空间；写候选槽，保留已确认系统。" />
      </node>
      <node TEXT="一次试启动">
        <node TEXT="先消耗试启动机会，再进入候选；默认版本仍可恢复。" />
      </node>
      <node TEXT="业务确认">
        <node TEXT="SSH 重连，核对网络、数据库和推理，成功后确认版本。" />
      </node>
    </node>
    <node TEXT="失败恢复与批量发布" POSITION="right">
      <node TEXT="下载或校验失败">
        <node TEXT="保留当前版本；按任务号续传或重试，避免重复切换。" />
      </node>
      <node TEXT="进入 Linux 后失败">
        <node TEXT="可主动回退；未确认则由试运行定时器请求重启。" />
      </node>
      <node TEXT="进入 Linux 前挂死">
        <node TEXT="需硬件看门狗触发复位，再由启动器选回已确认版本。" />
      </node>
      <node TEXT="批量发布｜规划">
        <node TEXT="单台试点后分批扩面，异常暂停，按设备留存结果。" />
      </node>
    </node>
    <node TEXT="验证进度与放行" POSITION="right">
      <node TEXT="样机已验证">
        <node TEXT="暂存、A 槽试启动、SSH 重连、主动回退及静态地址。" />
      </node>
      <node TEXT="业务待验">
        <node TEXT="已有端口和数据库检查；视频分析进程反复重启，待验推理。" />
      </node>
      <node TEXT="恢复待验">
        <node TEXT="超时回退、早期挂死复位、写入时掉电、确认后重启保持。" />
      </node>
      <node TEXT="跨版本待验">
        <node TEXT="V24 → V26 需单独验证首次接入、驱动组合与业务数据。" />
      </node>
    </node>
  </node>
</map>