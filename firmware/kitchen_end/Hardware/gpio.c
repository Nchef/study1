#include "gpio.h"

/* ============================================================================
 * 函数：GPIO_Module_Init
 * 功能：初始化 PA0 / PA1 为上拉输入（读 MQ 模块 DO），PA3 为推挽输出（驱动蜂鸣器）
 * 说明：三个引脚都在 GPIOA，时钟只需使能一次
 * ==========================================================================*/
void GPIO_Module_Init(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;    /* 标准库的 GPIO 配置结构体 */

    /* 1. 使能 GPIOA 时钟（PA0/PA1/PA3 同属 GPIOA） */
    RCC_APB2PeriphClockCmd(MQ2_CLK | MQ9_CLK | BEEP_CLK, ENABLE);

    /* 2. 蜂鸣器先输出"关"电平，再切成输出模式。
     *    顺序很重要：如果先切输出再置高，中间会有一个短暂低电平，
     *    上电瞬间蜂鸣器会"啪"一声。*/
    GPIO_SetBits(BEEP_PORT, BEEP_PIN);      /* ODR 先写 1 */

    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_Out_PP;   /* 推挽输出 */
    GPIO_InitStructure.GPIO_Pin   = BEEP_PIN;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;   /* 驱动蜂鸣器用 50MHz 足够 */
    GPIO_Init(BEEP_PORT, &GPIO_InitStructure);

    GPIO_SetBits(BEEP_PORT, BEEP_PIN);      /* 再确认一次：高电平 = 不响 */

    /* 3. PA0 上拉输入：模块 DO 是开集输出，模块板上已有上拉到 VCC 的电阻，
     *    这里再开内部上拉，防止模块掉电/线松时引脚浮空乱跳。*/
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_IPU;      /* 上拉输入 */
    GPIO_InitStructure.GPIO_Pin   = MQ2_PIN;
    GPIO_Init(MQ2_PORT, &GPIO_InitStructure);

    /* 4. PA1 上拉输入，配置同上 */
    GPIO_InitStructure.GPIO_Pin   = MQ9_PIN;
    GPIO_Init(MQ9_PORT, &GPIO_InitStructure);
}

/* ============================================================================
 * 函数：MQ2_IsAlarm
 * 返回：1 = 检测到烟雾（PA0 被模块拉低），0 = 正常
 * ==========================================================================*/
uint8_t MQ2_IsAlarm(void)
{
    if (GPIO_ReadInputDataBit(MQ2_PORT, MQ2_PIN) == MQ2_ALARM_LEVEL)
    {
        return 1u;
    }
    return 0u;
}

/* ============================================================================
 * 函数：MQ9_IsAlarm
 * 返回：1 = 检测到燃气（PA1 被模块拉低），0 = 正常
 * ==========================================================================*/
uint8_t MQ9_IsAlarm(void)
{
    if (GPIO_ReadInputDataBit(MQ9_PORT, MQ9_PIN) == MQ9_ALARM_LEVEL)
    {
        return 1u;
    }
    return 0u;
}

/* ============================================================================
 * 函数：Beep_On / Beep_Off
 * 说明：有源蜂鸣器，低电平响。两个函数都直接写 ODR，不做延时，
 *       这样主循环里可以放心地快速切换，不会阻塞。
 * ==========================================================================*/
void Beep_On(void)
{
    if (BEEP_ON_LEVEL == 0u)
    {
        GPIO_ResetBits(BEEP_PORT, BEEP_PIN);    /* 输出低 = 响 */
    }
    else
    {
        GPIO_SetBits(BEEP_PORT, BEEP_PIN);
    }
}

void Beep_Off(void)
{
    if (BEEP_OFF_LEVEL == 0u)
    {
        GPIO_ResetBits(BEEP_PORT, BEEP_PIN);
    }
    else
    {
        GPIO_SetBits(BEEP_PORT, BEEP_PIN);      /* 输出高 = 关 */
    }
}
