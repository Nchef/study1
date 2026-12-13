#include "dht22.h"
#include "Delay.h"          /* 江协 Delay 模块：Delay_ms / Delay_us */

/* ============================================================================
 * 本文件实现 DHT22 的完整单总线时序，全部使用江协标准库风格：
 *   - 只用 GPIO_Init / GPIO_ResetBits / GPIO_SetBits / GPIO_ReadInputDataBit
 *   - 不关中断、不用定时器捕获，靠 Delay_us 和"带超时的等待"完成
 *   - 任何一步失败都立即返回错误码，绝不死等（超时上限 100us）
 *
 * 时序要点（DHT22 数据手册）：
 *   主机拉低 >= 800us（这里用 2ms 更稳）→ 释放总线
 *   传感器应答：80us 低 + 80us 高
 *   之后 40bit，每 bit = 50us 低 + 高电平（26~28us = 0，70us = 1）
 *   判断方法：高电平开始后延时 40us 采样，还在高就是 1，已经变低就是 0
 * ==========================================================================*/

/* ----------------------------------------------------------------------------
 * 功能：把 DATA 脚切换成推挽输出（主机拉低总线时用）
 * --------------------------------------------------------------------------*/
static void DHT22_Pin_Output(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;

    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_Out_PP;
    GPIO_InitStructure.GPIO_Pin   = DHT22_PIN;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(DHT22_PORT, &GPIO_InitStructure);
}

/* ----------------------------------------------------------------------------
 * 功能：把 DATA 脚切换成上拉输入（释放总线、读传感器时用）
 * 说明：模块自带 4.7k~10k 上拉，这里再开内部上拉，双保险；
 *       单总线的空闲状态必须是高电平。
 * --------------------------------------------------------------------------*/
static void DHT22_Pin_Input(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;

    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_IPU;
    GPIO_InitStructure.GPIO_Pin   = DHT22_PIN;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(DHT22_PORT, &GPIO_InitStructure);
}

/* ----------------------------------------------------------------------------
 * 功能：等待 DATA 脚变成指定电平，最多等 limit_us 微秒
 * 参数：level    = 0 等低电平，1 等高电平
 *       limit_us = 超时上限（微秒）
 * 返回：1 = 等到了，0 = 超时
 * 说明：每次循环都有 Delay_us(1)，单次调用最长 100us，绝不会卡死主循环。
 * --------------------------------------------------------------------------*/
static uint8_t DHT22_WaitLevel(uint8_t level, uint16_t limit_us)
{
    uint16_t i;

    for (i = 0; i < limit_us; i++)
    {
        if (GPIO_ReadInputDataBit(DHT22_PORT, DHT22_PIN) == level)
        {
            return 1u;
        }
        Delay_us(1);
    }
    return 0u;
}

/* ----------------------------------------------------------------------------
 * 功能：DHT22 引脚初始化
 * 说明：只开时钟 + 引脚设为上拉输入，总线保持高电平（空闲态）。
 *       不在这里做任何延时，方便 main 里统一安排初始化顺序。
 * --------------------------------------------------------------------------*/
void DHT22_Init(void)
{
    RCC_APB2PeriphClockCmd(DHT22_CLK, ENABLE);  /* 使能 GPIOA 时钟 */
    GPIO_SetBits(DHT22_PORT, DHT22_PIN);        /* ODR 预置 1，切输出时不会产生低脉冲 */
    DHT22_Pin_Input();                          /* 空闲：输入 + 上拉 */
}

/* ----------------------------------------------------------------------------
 * 功能：读一次温湿度
 * 参数：out = 解析结果输出（调用者保证非空）
 * 返回：DHT22_OK 表示成功；其余见 DHT22_Status
 * 阻塞时间：约 6~7ms（其中 2ms 是协议要求的起始低电平），其余部分全是查询等待，
 *           不会出现"卡死"，最坏情况 40bit 全部超时也会在几十毫秒内返回。
 * --------------------------------------------------------------------------*/
DHT22_Status DHT22_Read(DHT22_Data *out)
{
    uint8_t  buf[5];            /* 40bit 数据，按字节存放 */
    uint8_t  i;                 /* 字节下标 */
    uint8_t  j;                 /* 位下标 */
    uint8_t  bit;               /* 当前读到的位 */
    uint16_t raw_h;             /* 原始湿度 16bit */
    uint16_t raw_t;             /* 原始温度 16bit */

    if (out == 0)
    {
        return DHT22_ERR_NO_RESPONSE;   /* 防御性判断，正常调用不会进来 */
    }

    for (i = 0; i < 5u; i++)
    {
        buf[i] = 0u;
    }

    /* ---------- 第 1 步：主机起始信号 ---------- */
    DHT22_Pin_Output();                          /* 切成输出 */
    GPIO_ResetBits(DHT22_PORT, DHT22_PIN);       /* 拉低总线 */
    Delay_ms(2);                                 /* 手册要求 >= 800us，用 2ms 留足余量 */

    /* ---------- 第 2 步：释放总线，等传感器应答 ---------- */
    GPIO_SetBits(DHT22_PORT, DHT22_PIN);         /* 输出高（释放） */
    DHT22_Pin_Input();                           /* 立刻切回输入，总线由上拉维持高 */
    Delay_us(30);                                /* 手册：主机释放后 20~40us 内传感器拉低 */

    /* ---------- 第 3 步：应答信号 80us 低 + 80us 高 ---------- */
    if (DHT22_WaitLevel(0, 100u) == 0u)          /* 等传感器把总线拉低 */
    {
        return DHT22_ERR_NO_RESPONSE;            /* 没反应：查 VCC/GND/DATA 三根线 */
    }
    if (DHT22_WaitLevel(1, 100u) == 0u)          /* 等这 80us 低电平结束 */
    {
        return DHT22_ERR_NO_RESPONSE;
    }
    if (DHT22_WaitLevel(0, 100u) == 0u)          /* 等 80us 应答高电平结束，进入第 1 位 */
    {
        return DHT22_ERR_NO_RESPONSE;
    }

    /* ---------- 第 4 步：连续读 40bit ---------- */
    for (i = 0; i < 5u; i++)
    {
        for (j = 0; j < 8u; j++)
        {
            /* 4.1 等这一位的 50us 低电平结束（总线变高 = 高电平脉宽开始） */
            if (DHT22_WaitLevel(1, 100u) == 0u)
            {
                return DHT22_ERR_TIMEOUT;
            }

            /* 4.2 高电平开始后延时 40us 再采样：
             *     0 的高电平只有 26~28us，40us 时已经变低 -> 读到 0
             *     1 的高电平有 70us，40us 时仍然是高 -> 读到 1
             *     40us 正好落在两者中间，两侧余量都 >10us */
            Delay_us(40);
            bit = GPIO_ReadInputDataBit(DHT22_PORT, DHT22_PIN);

            /* 4.3 把这一位从高位到低位塞进对应字节 */
            buf[i] = (uint8_t)((buf[i] << 1) | (bit ? 1u : 0u));

            /* 4.4 如果读到 1，必须等这 70us 高电平结束，否则下一位会对不齐 */
            if (bit != 0u)
            {
                if (DHT22_WaitLevel(0, 100u) == 0u)
                {
                    return DHT22_ERR_TIMEOUT;
                }
            }
        }
    }

    /* ---------- 第 5 步：校验和 ---------- */
    /* 前 4 个字节相加，取低 8 位，应等于第 5 个字节 */
    if ((uint8_t)(buf[0] + buf[1] + buf[2] + buf[3]) != buf[4])
    {
        return DHT22_ERR_CHECKSUM;               /* 有一位错就整帧丢弃，绝不显示错数据 */
    }

    /* ---------- 第 6 步：解析 ---------- */
    raw_h = (uint16_t)(((uint16_t)buf[0] << 8) | (uint16_t)buf[1]);   /* 湿度 */
    raw_t = (uint16_t)(((uint16_t)buf[2] << 8) | (uint16_t)buf[3]);   /* 温度 */

    out->humidity_x10 = (int16_t)raw_h;          /* 单位 0.1%RH */

    if ((raw_t & 0x8000u) != 0u)                 /* 最高位为 1：负温 */
    {
        /* DHT22 负温是"符号-数值"表示：低 15 位是绝对值，不是补码 */
        out->temperature_x10 = (int16_t)(-(int16_t)(raw_t & 0x7FFFu));
    }
    else
    {
        out->temperature_x10 = (int16_t)raw_t;
    }

    /* ---------- 第 7 步：量程检查 ---------- */
    /* DHT22 标称：湿度 0~100%RH，温度 -40~80℃。超出就是坏帧，宁可显示 --.- */
    if ((out->humidity_x10 < 0) || (out->humidity_x10 > 1000))
    {
        return DHT22_ERR_RANGE;
    }
    if ((out->temperature_x10 < -400) || (out->temperature_x10 > 800))
    {
        return DHT22_ERR_RANGE;
    }

    return DHT22_OK;
}
