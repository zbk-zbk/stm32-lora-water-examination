#include "ds18b20.h"
#include <stdio.h>
#include "FreeRTOS.h"
#include "task.h"

uint16_t tempMax = 373; /* 温度上限，单位 0.1 摄氏度 */
uint16_t tempMin = 150; /* 温度下限，单位 0.1 摄氏度 */
short temperature = 0;  /* 当前温度，单位 0.1 摄氏度 */

void Delay_us(uint32_t us);

/* 复位 DS18B20 单总线，产生传感器应答时序。 */
void DS18B20_Rst(void)
{
    DS18B20_IO_OUT();
    DS18B20_DQ_OUT(GPIO_PIN_RESET);
    Delay_us(750);
    DS18B20_DQ_OUT(GPIO_PIN_SET);
    Delay_us(15);
}

/* 检测 DS18B20 是否存在：0 表示有应答，1 表示未检测到。 */
uint8_t DS18B20_Check(void)
{
    uint8_t retry = 0;

    DS18B20_IO_IN();
    while (DS18B20_DQ_IN && retry < 200)
    {
        retry++;
        Delay_us(1);
    }
    if (retry >= 200)
    {
        return 1;
    }

    retry = 0;
    while (!DS18B20_DQ_IN && retry < 240)
    {
        retry++;
        Delay_us(1);
    }
    if (retry >= 240)
    {
        return 1;
    }

    return 0;
}

/* 按 1-Wire 时序读取一位数据。 */
uint8_t DS18B20_Read_Bit(void)
{
    uint8_t data;

    DS18B20_IO_OUT();
    DS18B20_DQ_OUT(GPIO_PIN_RESET);
    Delay_us(2);
    DS18B20_DQ_OUT(GPIO_PIN_SET);
    DS18B20_IO_IN();
    Delay_us(12);

    if (DS18B20_DQ_IN)
    {
        data = 1;
    }
    else
    {
        data = 0;
    }

    Delay_us(50);
    return data;
}

/* 连续读取 8 位并组成一个字节。 */
uint8_t DS18B20_Read_Byte(void)
{
    uint8_t i, j, dat;

    dat = 0;
    for (i = 1; i <= 8; i++)
    {
        j = DS18B20_Read_Bit();
        dat = (j << 7) | (dat >> 1);
    }

    return dat;
}

/* 按 1-Wire 时序向 DS18B20 写入一个字节。 */
void DS18B20_Write_Byte(uint8_t dat)
{
    uint8_t j;
    uint8_t testb;

    DS18B20_IO_OUT();
    for (j = 1; j <= 8; j++)
    {
        testb = dat & 0x01;
        dat = dat >> 1;
        if (testb)
        {
            DS18B20_DQ_OUT(GPIO_PIN_RESET);
            Delay_us(2);
            DS18B20_DQ_OUT(GPIO_PIN_SET);
            Delay_us(60);
        }
        else
        {
            DS18B20_DQ_OUT(GPIO_PIN_RESET);
            Delay_us(60);
            DS18B20_DQ_OUT(GPIO_PIN_SET);
            Delay_us(2);
        }
    }
}

/* 启动一次温度转换。 */
void DS18B20_Start(void)
{
    DS18B20_Rst();
    DS18B20_Check();
    DS18B20_Write_Byte(0xcc); /* 跳过 ROM 匹配 */
    DS18B20_Write_Byte(0x44); /* 启动温度转换 */
}

/* 初始化 DS18B20，返回 0 表示检测成功，返回 1 表示未找到设备。 */
uint8_t DS18B20_Init(void)
{
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_14, GPIO_PIN_SET);
    DS18B20_Rst();

    if (DS18B20_Check() == 1)
    {
        printf("DS18B20 Not Found!\r\n");
        return 1;
    }

    return 0;
}

/* 读取温度，返回值单位为 0.1 摄氏度；读取失败时返回上一次有效值。 */
short DS18B20_Get_Temp(void)
{
    uint8_t temp;
    uint8_t TL, TH;
    uint8_t presence;
    short tem;
    static short last_valid_temp = 250;

    taskENTER_CRITICAL();
    DS18B20_Start();
    taskEXIT_CRITICAL();

    vTaskDelay(pdMS_TO_TICKS(800)); /* 等待 12 位转换完成，典型最大 750ms */

    taskENTER_CRITICAL();
    DS18B20_Rst();
    presence = DS18B20_Check();
    if (presence == 0U)
    {
        DS18B20_Write_Byte(0xcc); /* 跳过 ROM 匹配 */
        DS18B20_Write_Byte(0xbe); /* 读取暂存器 */
        TL = DS18B20_Read_Byte();
        TH = DS18B20_Read_Byte();
    }
    taskEXIT_CRITICAL();

    if (presence != 0U)
    {
        return last_valid_temp;
    }

    if ((TL == 0U) && (TH == 0U))
    {
        return last_valid_temp;
    }

    if (TH > 7U)
    {
        TH = (uint8_t)~TH;
        TL = (uint8_t)~TL;
        temp = 0U;
    }
    else
    {
        temp = 1U;
    }

    tem = TH;
    tem <<= 8;
    tem += TL;
    tem = (short)((float)tem * 0.625f);

    if (temp)
    {
        last_valid_temp = tem;
    }
    else
    {
        last_valid_temp = (short)-tem;
    }

    return last_valid_temp;
}

void Delay_us(uint32_t udelay)
{
    __IO uint32_t Delay = udelay * 21U;

    while (Delay--)
    {
        __NOP();
    }
}