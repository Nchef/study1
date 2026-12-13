"""本地决策 / 聚合层（里程碑1：先做简单分级，后续扩展合并判定）。

申报书要求：人异常 + 环境异常在本地合并、分级升级；断网也照常。
这里先把"类型 -> 级别"映射出来，给 Web 看板和后续升级判定打底。
"""

TYPE_NAMES = {
    0x01: "人体状态",
    0x02: "环境告警",
    0x03: "问询事件",
    0x04: "按键确认",
}
SRC_NAMES = {1: "ESP32", 2: "STM32"}  # SRC=2 为社区版预留位：当前家庭版中 STM32 只接 ESP32，不直连树莓派

# 人体状态枚举（TYPE=0x01 的 payload 第1字节）
HUMAN_STATUS = {0x00: "无人", 0x01: "有人", 0x02: "静止", 0x03: "活动", 0x04: "危险区闯入"}
# 环境告警枚举（TYPE=0x02 的 payload 第1字节，对齐 STM32 实际传感器：烟雾/燃气/高温/温湿度）
ENV_ALARM = {0x01: "烟雾", 0x02: "燃气", 0x03: "高温", 0x04: "温湿度"}


def decide(event: dict) -> str:
    """返回事件级别：info / warning / critical。里程碑1先用类型粗分。"""
    t = event.get("type")
    if t == 0x02:
        return "warning"  # 环境告警
    if t == 0x03:
        return "warning"  # 问询 / 异常
    if t == 0x01:
        p = event.get("payload", b"")
        if p and p[0] == 0x04:
            return "critical"  # 危险区闯入
    return "info"
