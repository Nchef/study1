#ifndef __DHT22_H
#define __DHT22_H

#include "stm32f10x.h"

/* ============================================================================
 * DHT22 / AM2302 单总线驱动（PA2）
 *
 * 硬件要求：
 *   1. 模块 VCC 必须接 3.3V，不要接 5V —— DATA 线电平跟随 VCC，
 *      接 5V 时 DATA 会把 5V 灌进 PA2（PA2 不是 5V 容忍脚）。
 *   2. 带底板的模块已内置上拉电阻，不用再外接 4.7k。
 *   3. 采样间隔必须 >= 2 秒，否则芯片不响应。
 *
 * 数据格式：40bit = 湿度高8 + 湿度低8 + 温度高8 + 温度低8 + 校验8
 *   湿度、温度都是"放大 10 倍的整数"（如 256 表示 25.6）
 *   温度最高位为 1 表示负温，采用"符号-数值"表示（不是补码）
 * ==========================================================================*/

#define DHT22_PORT          GPIOA
#define DHT22_PIN           GPIO_Pin_2
#define DHT22_CLK           RCC_APB2Periph_GPIOA

/* 读取结果状态码：0 表示成功，其余为具体错误，方便屏幕/串口区分 */
typedef enum
{
    DHT22_OK = 0,               /* 读取成功 */
    DHT22_ERR_NO_RESPONSE,      /* 没有应答：线没接、传感器没供电、或没接 3.3V */
    DHT22_ERR_TIMEOUT,          /* 时序超时：线太长/干扰大/上拉不足 */
    DHT22_ERR_CHECKSUM,         /* 校验和错误：数据被打断，丢弃本次结果 */
    DHT22_ERR_RANGE             /* 数值超出传感器量程：视为坏帧 */
} DHT22_Status;

/* 解析后的数据，全部用"×10 整数"保存，避免浮点误差和 printf 浮点库依赖 */
typedef struct
{
    int16_t temperature_x10;    /* 温度 ×10，单位 0.1℃；-56 表示 -5.6℃ */
    int16_t humidity_x10;       /* 湿度 ×10，单位 0.1%RH；583 表示 58.3% */
} DHT22_Data;

void DHT22_Init(void);                          /* 引脚初始化，总线置为空闲高电平 */
DHT22_Status DHT22_Read(DHT22_Data *out);       /* 读一次，成功返回 DHT22_OK */

#endif /* __DHT22_H */
